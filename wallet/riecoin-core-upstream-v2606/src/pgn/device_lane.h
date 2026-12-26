// Distributed under the MIT software license, see COPYING.
#ifndef BITCOIN_PGN_DEVICE_LANE_H
#define BITCOIN_PGN_DEVICE_LANE_H

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pgn::device {

// The computers of one person exchange small opaque frames through any node that offers this lane. The node checks only
// their shape and their pace; it can't read them (TLS 1.3 between the two computers). Everything is bounded, a full queue
// drops, and nothing here ever waits: Work, blocks and Social come first.
inline constexpr std::size_t HEADER{22};  // version 1, kind 1, token 16, sequence 4
inline constexpr std::size_t MAX_FRAME{HEADER + 4096};
inline constexpr std::size_t MAX_PENDING{256};
inline constexpr std::size_t MAX_PENDING_PER_PEER{32};
inline constexpr auto RECEIVE_INTERVAL = std::chrono::milliseconds{15};
inline constexpr int RECEIVE_BURST{32};
inline constexpr auto SEND_INTERVAL = std::chrono::milliseconds{10};
inline constexpr auto OUTBOUND_LIFE = std::chrono::seconds{15};

inline bool ValidFrame(std::string_view frame)
{
    if (frame.size() < HEADER || frame.size() > MAX_FRAME || frame[0] != 1) return false;
    const auto body = frame.size() - HEADER;
    if (frame[1] == 5) return body != 0;  // data
    if (frame.substr(HEADER - 4, 4) != std::string_view{"\0\0\0\0", 4}) return false;
    switch (frame[1]) {
    case 1: case 4: case 6: return body == 0;  // register, accept, close
    case 2: case 3: return body == 16;         // open, offer
    default: return false;
    }
}

struct Message {
    std::int64_t peer;
    std::string frame;
    std::chrono::steady_clock::time_point at{};
};

class Lane {
public:
    using Clock = std::chrono::steady_clock;

    void Connect(std::int64_t peer)
    {
        std::lock_guard lock{m_mutex};
        m_peers.try_emplace(peer);
    }

    void Forget(std::int64_t peer)
    {
        std::lock_guard lock{m_mutex};
        m_peers.erase(peer);
        std::erase_if(m_inbound, [peer](const auto& entry) { return entry.peer == peer; });
        std::erase_if(m_outbound, [peer](const auto& entry) { return entry.peer == peer; });
        m_has_outbound.store(!m_outbound.empty(), std::memory_order_relaxed);
    }

    bool HasOutbound() const { return m_has_outbound.load(std::memory_order_relaxed); }

    bool Queue(std::int64_t peer, std::string_view frame, Clock::time_point now = Clock::now())
    {
        if (!ValidFrame(frame)) return false;
        std::lock_guard lock{m_mutex};
        // A circuit lasts no longer than this: a neighbour that stopped reading keeps no place from the others.
        while (!m_outbound.empty() && now - m_outbound.front().at > OUTBOUND_LIFE) m_outbound.pop_front();
        if (!m_peers.contains(peer) || !HasSpace(m_outbound, peer)) return false;
        m_outbound.push_back({peer, std::string{frame}, now});
        m_has_outbound.store(true, std::memory_order_relaxed);
        return true;
    }

    void Receive(std::int64_t peer, std::string_view frame, Clock::time_point now = Clock::now())
    {
        if (!ValidFrame(frame)) return;
        std::unique_lock lock{m_mutex, std::try_to_lock};
        if (!lock) return;
        const auto entry = m_peers.find(peer);
        if (entry == m_peers.end() || entry->second.receive_after > now || !HasSpace(m_inbound, peer)) return;
        entry->second.receive_after = std::max(entry->second.receive_after, now - (RECEIVE_BURST - 1) * RECEIVE_INTERVAL) + RECEIVE_INTERVAL;
        m_inbound.push_back({peer, std::string{frame}});
    }

    std::optional<Message> Poll()
    {
        std::lock_guard lock{m_mutex};
        if (m_inbound.empty()) return std::nullopt;
        auto entry = std::move(m_inbound.front());
        m_inbound.pop_front();
        return entry;
    }

    template <typename Sender>
    void Drain(std::int64_t peer, Sender&& send, Clock::time_point now = Clock::now())
    {
        std::unique_lock lock{m_mutex, std::try_to_lock};
        if (!lock) return;
        const auto link = m_peers.find(peer);
        if (link == m_peers.end() || now < link->second.send_after) return;
        const auto entry = std::ranges::find(m_outbound, peer, &Message::peer);
        if (entry == m_outbound.end()) return;
        std::vector<unsigned char> bytes{entry->frame.begin(), entry->frame.end()};
        if (!send(bytes)) return;
        m_outbound.erase(entry);
        link->second.send_after = now + SEND_INTERVAL;
        m_has_outbound.store(!m_outbound.empty(), std::memory_order_relaxed);
    }

private:
    struct Peer {
        Clock::time_point receive_after{};
        Clock::time_point send_after{};
    };

    static bool HasSpace(const std::deque<Message>& queue, std::int64_t peer)
    {
        return queue.size() < MAX_PENDING &&
            std::ranges::count(queue, peer, &Message::peer) < static_cast<std::ptrdiff_t>(MAX_PENDING_PER_PEER);
    }

    std::mutex m_mutex;
    std::atomic_bool m_has_outbound{false};
    std::unordered_map<std::int64_t, Peer> m_peers;
    std::deque<Message> m_inbound;
    std::deque<Message> m_outbound;
};

} // namespace pgn::device
#endif // BITCOIN_PGN_DEVICE_LANE_H
