// Distributed under the MIT software license, see COPYING.
#ifndef BITCOIN_PGN_CORPUS_TRANSPORT_H
#define BITCOIN_PGN_CORPUS_TRANSPORT_H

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

enum class Role { Disabled, Repository, Miner };

class Transport {
public:
    explicit Transport(Role role = Role::Repository) : m_role{role} {}

    void Connect(std::int64_t peer, Role role = Role::Repository, bool live = false, bool advertised = true)
    {
        std::lock_guard lock{m_mutex};
        m_peers.try_emplace(peer, Peer{role, live, advertised});
        UpdateOutbound();
    }

    void Forget(std::int64_t peer)
    {
        std::lock_guard lock{m_mutex};
        m_peers.erase(peer);
        Discard(peer);
    }

    bool SetRepository(bool enabled)
    {
        std::lock_guard lock{m_mutex};
        if (m_role == Role::Miner) return false;
        m_role = enabled ? Role::Repository : Role::Disabled;
        if (!enabled) {
            m_inbound.clear();
            m_outbound.clear();
        }
        UpdateOutbound();
        return true;
    }

    bool HasOutbound() const { return m_has_outbound.load(std::memory_order_relaxed); }

    Role PeerRole(std::int64_t peer) const
    {
        std::lock_guard lock{m_mutex};
        auto entry = m_peers.find(peer);
        return entry != m_peers.end() && CanExchange(entry->second) ? entry->second.role : Role::Disabled;
    }

    bool Queue(std::int64_t peer, std::string_view payload)
    {
        if (payload.empty() || payload.front() == '\0' || payload.size() > MAX_PAYLOAD) return false;
        std::lock_guard lock{m_mutex};
        auto entry = m_peers.find(peer);
        if (entry == m_peers.end() || !CanExchange(entry->second) || !HasSpace(m_outbound, peer)) return false;
        m_outbound.push_back({peer, {payload.begin(), payload.end()}});
        m_has_outbound.store(true, std::memory_order_relaxed);
        return true;
    }

    void Receive(std::int64_t peer, const char* data, std::size_t size)
    {
        if (size == 0 || size > MAX_PAYLOAD) return;
        if (data[0] == '\0') {
            if (size != 2 || (data[1] != 0 && data[1] != 1)) return;
            std::lock_guard lock{m_mutex};
            auto entry = m_peers.find(peer);
            if (entry != m_peers.end() && entry->second.live) {
                const auto role = data[1] ? Role::Repository : Role::Disabled;
                if (entry->second.role == role) return;
                entry->second.role = role;
                if (!data[1]) Discard(peer);
            }
            return;
        }
        std::unique_lock lock{m_mutex, std::try_to_lock};
        if (!lock) return;
        auto entry = m_peers.find(peer);
        if (entry == m_peers.end() || !CanExchange(entry->second) || !HasSpace(m_inbound, peer)) return;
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
        if (!lock) return;
        const auto now = std::chrono::steady_clock::now();
        if (now < m_send_after) return;
        auto remote = m_peers.find(peer);
        if (remote == m_peers.end()) return;
        const bool enabled = m_role == Role::Repository;
        if (remote->second.live && remote->second.advertised != enabled) {
            std::vector<unsigned char> control{0, static_cast<unsigned char>(enabled)};
            if (send(control)) {
                remote->second.advertised = enabled;
                m_send_after = now + SEND_INTERVAL;
                UpdateOutbound();
            }
            return;
        }
        if (!CanExchange(remote->second)) return;
        const auto entry = std::ranges::find(m_outbound, peer, &Outbound::peer);
        if (entry == m_outbound.end() || !send(entry->bytes)) return;
        m_outbound.erase(entry);
        m_send_after = now + SEND_INTERVAL;
        UpdateOutbound();
    }

private:
    struct Peer {
        Role role;
        bool live;
        bool advertised;
    };

    bool CanExchange(const Peer& peer) const
    {
        return (m_role == Role::Repository && (peer.role == Role::Repository ||
                    (peer.role == Role::Miner && peer.advertised))) ||
            (m_role == Role::Miner && peer.role == Role::Repository);
    }

    void Discard(std::int64_t peer)
    {
        std::erase_if(m_inbound, [peer](const auto& entry) { return entry.peer == peer; });
        std::erase_if(m_outbound, [peer](const auto& entry) { return entry.peer == peer; });
        UpdateOutbound();
    }

    void UpdateOutbound()
    {
        const bool enabled = m_role == Role::Repository;
        m_has_outbound.store(!m_outbound.empty() || std::ranges::any_of(m_peers, [enabled](const auto& entry) {
            return entry.second.live && entry.second.advertised != enabled;
        }), std::memory_order_relaxed);
    }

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

    mutable std::mutex m_mutex;
    std::atomic_bool m_has_outbound{false};
    Role m_role;
    std::unordered_map<std::int64_t, Peer> m_peers;
    std::deque<Message> m_inbound;
    std::deque<Outbound> m_outbound;
    std::chrono::steady_clock::time_point m_send_after{};
};

} // namespace pgn::corpus
#endif // BITCOIN_PGN_CORPUS_TRANSPORT_H
