// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef PGN_WORK_TRANSPORT_H
#define PGN_WORK_TRANSPORT_H

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace pgn::work {
using PeerId = int64_t;
using RequestId = std::array<unsigned char, 16>;
using ExchangeId = std::pair<PeerId, RequestId>;
using Wire = std::vector<unsigned char>;
using Clock = std::chrono::steady_clock;

inline constexpr unsigned char VERSION{1};
inline constexpr unsigned char HELLO{0}, OFFER{1}, REPLY{2}, ACK{3};
inline constexpr size_t MAX_PAYLOAD{64 * 1024};
inline constexpr size_t FRAME_HEADER{2 + RequestId{}.size()};
inline constexpr size_t MAX_EXCHANGES{64}, MAX_PER_PEER{4}, MAX_PEERS{32}, MAX_COMPLETED{128};
inline constexpr auto EXCHANGE_LIFETIME{std::chrono::seconds{15}};
inline constexpr auto MAX_WAIT{std::chrono::milliseconds{250}};

struct Message {
    PeerId peer;
    RequestId id;
    std::string payload;
};

inline Wire Encode(bool reply, const RequestId& id, const std::string& payload)
{
    Wire bytes;
    bytes.reserve(FRAME_HEADER + payload.size());
    bytes.push_back(VERSION);
    bytes.push_back(reply ? REPLY : OFFER);
    bytes.insert(bytes.end(), id.begin(), id.end());
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    return bytes;
}

/** Transport only. The local Work service checks the signed offer and response. */
class Transport {
public:
    // Called only for a peer to which we advertised after VERACK.
    bool Receive(PeerId peer, std::span<const unsigned char> frame, Clock::time_point now = Clock::now())
    {
        if (frame.size() < 2 || frame[0] != VERSION) return false;
        if (frame[1] == HELLO || frame[1] == ACK) {
            if (frame.size() != 2) return false;
            std::lock_guard lock{m_mutex};
            if (frame[1] == HELLO) {
                return m_peers.size() < MAX_PEERS && m_peers.try_emplace(peer, false).second;
            }
            auto item = m_peers.find(peer);
            if (item == m_peers.end() || item->second) return false;
            item->second = true;
            return true;
        }
        if ((frame[1] != OFFER && frame[1] != REPLY) || frame.size() <= FRAME_HEADER ||
            frame.size() > FRAME_HEADER + MAX_PAYLOAD) return false;
        const bool reply = frame[1] == REPLY;
        RequestId id;
        std::copy_n(frame.begin() + 2, id.size(), id.begin());
        std::lock_guard lock{m_mutex};
        if (!Negotiated(peer)) return false;
        Expire(now);
        const Key key{peer, id, reply}; // An incoming reply matches a local offer.
        auto exchange = Find(key);
        if (reply) {
            if (exchange == m_exchanges.end() || exchange->state != State::OFFER_SENT) return false;
            exchange->message.payload.assign(frame.begin() + FRAME_HEADER, frame.end());
            exchange->state = State::REPLY_READY;
        } else {
            if (exchange != m_exchanges.end() || Completed(key) || !HasCapacity(key)) return false;
            m_exchanges.push_back({{peer, id, {frame.begin() + FRAME_HEADER, frame.end()}},
                                   false, State::OFFER_READY, now + EXCHANGE_LIFETIME});
        }
        m_ready.notify_all();
        return true;
    }

    bool Send(PeerId peer, const RequestId& id, bool reply, std::string payload, Clock::time_point now = Clock::now())
    {
        if (payload.empty() || payload.size() > MAX_PAYLOAD) return false;
        std::lock_guard lock{m_mutex};
        if (!Negotiated(peer)) return false;
        Expire(now);
        const Key key{peer, id, !reply};
        auto exchange = Find(key);
        if (reply) {
            if (exchange == m_exchanges.end() || exchange->state != State::OFFER_CLAIMED) return false;
            exchange->message.payload = std::move(payload);
            exchange->state = State::REPLY_QUEUED;
        } else {
            if (exchange != m_exchanges.end() || Completed(key) || !HasCapacity(key)) return false;
            m_exchanges.push_back({{peer, id, std::move(payload)}, true, State::OFFER_QUEUED, now + EXCHANGE_LIFETIME});
        }
        return true;
    }

    std::optional<Wire> Drain(PeerId peer, Clock::time_point now = Clock::now())
    {
        std::lock_guard lock{m_mutex};
        Expire(now);
        auto queued = [this, peer](State state) {
            return std::find_if(m_exchanges.begin(), m_exchanges.end(), [peer, state](const Exchange& entry) {
                return entry.message.peer == peer && entry.state == state;
            });
        };
        auto exchange = queued(State::REPLY_QUEUED);
        if (exchange == m_exchanges.end()) exchange = queued(State::OFFER_QUEUED);
        if (exchange == m_exchanges.end()) return std::nullopt;
        const bool reply = exchange->state == State::REPLY_QUEUED;
        Wire bytes = Encode(reply, exchange->message.id, exchange->message.payload);
        if (reply) {
            Finish(exchange);
        } else {
            std::string{}.swap(exchange->message.payload);
            exchange->state = State::OFFER_SENT;
        }
        return bytes;
    }

    std::optional<Message> Poll(bool reply, std::chrono::milliseconds wait = {},
                                const std::optional<ExchangeId>& filter = std::nullopt)
    {
        std::unique_lock lock{m_mutex};
        if (filter && !Negotiated(filter->first)) return std::nullopt;
        const auto generation = m_disconnects;
        auto ready = [&] {
            Expire(Clock::now());
            return Ready(reply, filter);
        };
        if (ready() == m_exchanges.end() && wait.count() > 0) {
            m_ready.wait_for(lock, std::min(wait, MAX_WAIT), [&] {
                return ready() != m_exchanges.end() || generation != m_disconnects;
            });
        }
        auto exchange = ready();
        if (exchange == m_exchanges.end()) return std::nullopt;
        Message message{exchange->message.peer, exchange->message.id, std::move(exchange->message.payload)};
        if (reply) Finish(exchange);
        else exchange->state = State::OFFER_CLAIMED;
        return message;
    }

    void Forget(PeerId peer)
    {
        std::lock_guard lock{m_mutex};
        if (!m_peers.erase(peer)) return;
        m_exchanges.remove_if([peer](const Exchange& entry) { return entry.message.peer == peer; });
        m_completed.remove_if([peer](const Key& key) { return key.peer == peer; });
        ++m_disconnects;
        m_ready.notify_all();
    }

    std::vector<PeerId> Peers() const
    {
        std::lock_guard lock{m_mutex};
        std::vector<PeerId> peers;
        for (const auto& [id, acknowledged] : m_peers) {
            if (acknowledged) peers.push_back(id);
        }
        return peers;
    }

private:
    enum class State { OFFER_READY, OFFER_CLAIMED, OFFER_QUEUED, OFFER_SENT, REPLY_QUEUED, REPLY_READY };

    struct Key {
        PeerId peer;
        RequestId id;
        bool initiated_here;
        bool operator==(const Key&) const = default;
    };

    struct Exchange {
        Message message;
        bool initiated_here;
        State state;
        Clock::time_point expires;
        Key Identity() const { return {message.peer, message.id, initiated_here}; }
    };

    using Iterator = std::list<Exchange>::iterator;
    Iterator Find(const Key& key)
    {
        return std::find_if(m_exchanges.begin(), m_exchanges.end(),
                            [&](const Exchange& entry) { return entry.Identity() == key; });
    }

    Iterator Ready(bool reply, const std::optional<ExchangeId>& filter)
    {
        const auto state = reply ? State::REPLY_READY : State::OFFER_READY;
        return std::find_if(m_exchanges.begin(), m_exchanges.end(),
                            [state, &filter](const Exchange& entry) {
            return entry.state == state &&
                (!filter || (entry.message.peer == filter->first && entry.message.id == filter->second));
        });
    }

    bool HasCapacity(const Key& key) const
    {
        size_t direction{0}, peer{0};
        for (const Exchange& entry : m_exchanges) {
            if (entry.initiated_here != key.initiated_here) continue;
            ++direction;
            if (entry.message.peer == key.peer) ++peer;
        }
        return direction < MAX_EXCHANGES / 2 && peer < MAX_PER_PEER;
    }

    bool Completed(const Key& key) const
    {
        return std::find(m_completed.begin(), m_completed.end(), key) != m_completed.end();
    }

    bool Negotiated(PeerId peer) const
    {
        const auto item = m_peers.find(peer);
        return item != m_peers.end() && item->second;
    }

    void Finish(Iterator exchange)
    {
        if (m_completed.size() == MAX_COMPLETED) m_completed.pop_front();
        m_completed.push_back(exchange->Identity());
        m_exchanges.erase(exchange);
    }

    void Expire(Clock::time_point now)
    {
        // A late reply for an expired offer cannot match a new exchange with its id.
        for (auto entry = m_exchanges.begin(); entry != m_exchanges.end();) {
            auto current = entry++;
            if (now >= current->expires) Finish(current);
        }
    }

    mutable std::mutex m_mutex;
    std::condition_variable m_ready;
    std::map<PeerId, bool> m_peers;
    std::list<Exchange> m_exchanges;
    std::list<Key> m_completed;
    uint64_t m_disconnects{0};
};
} // namespace pgn::work

#endif // PGN_WORK_TRANSPORT_H
