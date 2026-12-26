// Distributed under the MIT software license, see COPYING.
#ifndef BITCOIN_PGN_CORPUS_TRANSPORT_H
#define BITCOIN_PGN_CORPUS_TRANSPORT_H

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace pgn::corpus {

inline constexpr std::size_t MAX_PAYLOAD{32 * 1024};
inline constexpr std::size_t MAX_PENDING{16};
inline constexpr std::size_t MAX_PENDING_PER_PEER{4};
inline constexpr std::chrono::milliseconds SEND_INTERVAL{20};

struct Message {
    std::int64_t peer;
    std::string payload;
};

class Transport {
public:
    void Connect(std::int64_t peer)
    {
        std::lock_guard lock{m_mutex};
        m_peers.insert(peer);
    }

    void Forget(std::int64_t peer)
    {
        std::lock_guard lock{m_mutex};
        m_peers.erase(peer);
        std::erase_if(m_inbound, [peer](const auto& entry) { return entry.peer == peer; });
        std::erase_if(m_outbound, [peer](const auto& entry) { return entry.peer == peer; });
    }

    bool Queue(std::int64_t peer, std::string_view payload)
    {
        if (payload.empty() || payload.size() > MAX_PAYLOAD) return false;
        std::lock_guard lock{m_mutex};
        if (!m_peers.contains(peer) || !HasSpace(m_outbound, peer)) return false;
        m_outbound.push_back({peer, {payload.begin(), payload.end()}});
        return true;
    }

    void Receive(std::int64_t peer, const char* data, std::size_t size)
    {
        if (size == 0 || size > MAX_PAYLOAD) return;
        std::unique_lock lock{m_mutex, std::try_to_lock};
        if (!lock || !m_peers.contains(peer) || !HasSpace(m_inbound, peer)) return;
        m_inbound.push_back({peer, std::string{data, size}});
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
    void Drain(std::int64_t peer, Sender&& send)
    {
        std::unique_lock lock{m_mutex, std::try_to_lock};
        if (!lock || m_outbound.empty()) return;
        const auto now = std::chrono::steady_clock::now();
        if (now < m_send_after) return;
        const auto entry = std::ranges::find(m_outbound, peer, &Outbound::peer);
        if (entry == m_outbound.end() || !send(entry->bytes)) return;
        m_outbound.erase(entry);
        m_send_after = now + SEND_INTERVAL;
    }

private:
    struct Outbound {
        std::int64_t peer;
        std::vector<unsigned char> bytes;
    };

    template <typename Entry>
    static bool HasSpace(const std::deque<Entry>& queue, std::int64_t peer)
    {
        return queue.size() < MAX_PENDING &&
            std::ranges::count(queue, peer, &Entry::peer) < static_cast<std::ptrdiff_t>(MAX_PENDING_PER_PEER);
    }

    std::mutex m_mutex;
    std::unordered_set<std::int64_t> m_peers;
    std::deque<Message> m_inbound;
    std::deque<Outbound> m_outbound;
    std::chrono::steady_clock::time_point m_send_after{};
};

} // namespace pgn::corpus
#endif // BITCOIN_PGN_CORPUS_TRANSPORT_H
