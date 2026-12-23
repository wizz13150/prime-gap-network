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
// Every peer has its own exchanges and no other bound: with 32 for all, a node at a new block dropped the questions
// of peers that had asked almost nothing, silently (bench zero-doublon66, 22 Dec 2026). At most MAX_PEERS *
// MAX_PER_PEER each way, 32 MiB of payloads each.
inline constexpr size_t MAX_PER_PEER{4}, MAX_PEERS{128}, MAX_COMPLETED{512};
// Inbound peers may hold at most this many Work peer places: the rest stay free for
// the peers this node chose itself (outbound and manual), so inbound connections
// alone cannot take every place (hostile-peer audit, I1).
inline constexpr size_t MAX_INBOUND_PEERS{96};
inline constexpr auto EXCHANGE_LIFETIME{std::chrono::seconds{15}};
inline constexpr auto MAX_WAIT{std::chrono::milliseconds{250}};

/** What a received frame is: accepted, refused for a reason an honest peer can meet
 *  (a full table, a late reply), or malformed, which no honest peer ever sends. */
enum class Verdict { ACCEPTED, REFUSED, MALFORMED };

/** Strict UTF-8 (no overlong form, no surrogate, at most U+10FFFF). Work payloads are
 *  JSON text; anything else is refused before it can take an exchange slot. */
inline bool ValidUtf8(std::span<const unsigned char> bytes)
{
    size_t i{0};
    while (i < bytes.size()) {
        const unsigned char lead = bytes[i];
        if (lead < 0x80) { ++i; continue; }
        size_t extra;
        uint32_t point;
        if (lead >= 0xC2 && lead <= 0xDF) { extra = 1; point = lead & 0x1F; }
        else if (lead >= 0xE0 && lead <= 0xEF) { extra = 2; point = lead & 0x0F; }
        else if (lead >= 0xF0 && lead <= 0xF4) { extra = 3; point = lead & 0x07; }
        else return false;
        if (bytes.size() - i <= extra) return false;
        for (size_t k = 1; k <= extra; ++k) {
            const unsigned char next = bytes[i + k];
            if ((next & 0xC0) != 0x80) return false;
            point = (point << 6) | (next & 0x3F);
        }
        if ((extra == 2 && point < 0x800) || (extra == 3 && point < 0x10000) ||
            (point >= 0xD800 && point <= 0xDFFF) || point > 0x10FFFF) return false;
        i += extra + 1;
    }
    return true;
}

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
        return Judge(peer, frame, false, now) == Verdict::ACCEPTED;
    }

    // Same, with the verdict the caller uses to punish a malformed frame. `inbound` is
    // whether the peer connected to us; it only matters for its first HELLO.
    Verdict Judge(PeerId peer, std::span<const unsigned char> frame, bool inbound, Clock::time_point now = Clock::now())
    {
        if (frame.empty()) return Verdict::MALFORMED;
        // An unknown version or kind is ignored, never punished: like the Core with unknown
        // messages, so a later transport version does not get new nodes banned by old ones.
        if (frame[0] != VERSION) return Verdict::REFUSED;
        if (frame.size() < 2) return Verdict::MALFORMED;
        if (frame[1] != HELLO && frame[1] != ACK && frame[1] != OFFER && frame[1] != REPLY) return Verdict::REFUSED;
        if (frame[1] == HELLO || frame[1] == ACK) {
            if (frame.size() != 2) return Verdict::MALFORMED;
            std::lock_guard lock{m_mutex};
            if (frame[1] == HELLO) {
                if (m_peers.contains(peer)) return Verdict::MALFORMED; // a peer says HELLO once
                if (m_peers.size() >= MAX_PEERS || (inbound && InboundPeers() >= MAX_INBOUND_PEERS)) {
                    return Verdict::REFUSED;
                }
                m_peers.emplace(peer, Place{false, inbound});
                return Verdict::ACCEPTED;
            }
            auto item = m_peers.find(peer);
            if (item == m_peers.end()) return Verdict::REFUSED; // its HELLO found no free place
            if (item->second.acknowledged) return Verdict::MALFORMED;
            item->second.acknowledged = true;
            return Verdict::ACCEPTED;
        }
        if (frame.size() <= FRAME_HEADER ||
            frame.size() > FRAME_HEADER + MAX_PAYLOAD || !ValidUtf8(frame.subspan(FRAME_HEADER))) {
            return Verdict::MALFORMED;
        }
        const bool reply = frame[1] == REPLY;
        RequestId id;
        std::copy_n(frame.begin() + 2, id.size(), id.begin());
        std::lock_guard lock{m_mutex};
        if (!Negotiated(peer)) return Verdict::REFUSED;
        Expire(now);
        const Key key{peer, id, reply}; // An incoming reply matches a local offer.
        auto exchange = Find(key);
        if (reply) {
            // A reply after its offer expired is late, not hostile.
            if (exchange == m_exchanges.end() || exchange->state != State::OFFER_SENT) return Verdict::REFUSED;
            exchange->message.payload.assign(frame.begin() + FRAME_HEADER, frame.end());
            exchange->state = State::REPLY_READY;
        } else {
            if (exchange != m_exchanges.end() || Completed(key) || !HasCapacity(key)) return Verdict::REFUSED;
            m_exchanges.push_back({{peer, id, {frame.begin() + FRAME_HEADER, frame.end()}},
                                   false, State::OFFER_READY, now + EXCHANGE_LIFETIME});
        }
        m_ready.notify_all();
        return Verdict::ACCEPTED;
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
        // One frame per peer per turn. New replies must not starve an older offer.
        auto exchange = std::find_if(m_exchanges.begin(), m_exchanges.end(), [peer](const Exchange& entry) {
            return entry.message.peer == peer &&
                   (entry.state == State::REPLY_QUEUED || entry.state == State::OFFER_QUEUED);
        });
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
        for (const auto& [id, place] : m_peers) {
            if (place.acknowledged) peers.push_back(id);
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
        const auto open = std::count_if(m_exchanges.begin(), m_exchanges.end(), [&](const Exchange& entry) {
            return entry.initiated_here == key.initiated_here && entry.message.peer == key.peer;
        });
        return static_cast<size_t>(open) < MAX_PER_PEER;
    }

    bool Completed(const Key& key) const
    {
        return std::find(m_completed.begin(), m_completed.end(), key) != m_completed.end();
    }

    bool Negotiated(PeerId peer) const
    {
        const auto item = m_peers.find(peer);
        return item != m_peers.end() && item->second.acknowledged;
    }

    size_t InboundPeers() const
    {
        return std::count_if(m_peers.begin(), m_peers.end(), [](const auto& item) { return item.second.inbound; });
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
    struct Place {
        bool acknowledged;
        bool inbound;
    };
    std::map<PeerId, Place> m_peers;
    std::list<Exchange> m_exchanges;
    std::list<Key> m_completed;
    uint64_t m_disconnects{0};
};
} // namespace pgn::work

#endif // PGN_WORK_TRANSPORT_H
