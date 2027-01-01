// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <sync.h>
#include <uint256.h>

#include <deque>
#include <memory>
#include <utility>

namespace pgn::core {
// What was read from the outputs of the last coinbases, for the several places that read them again and for the blocks
// that are made ready while they wait. A transaction id covers every output: the same id and the same limits give the
// same reading. A reading cannot be changed once it is kept, and only a whole, well-formed one is kept.
template <typename Budget, typename Reading>
class RecentReadings {
public:
    // The blocks that wait, the one being judged and the one it pays.
    static constexpr std::size_t CAPACITY{48};

    std::shared_ptr<const Reading> Find(const uint256& coinbase, const Budget& budget)
    {
        LOCK(m_mutex);
        for (const auto& item : m_items) {
            if (item.coinbase == coinbase && item.budget == budget) return item.reading;
        }
        return nullptr;
    }

    void Keep(const uint256& coinbase, const Budget& budget, std::shared_ptr<const Reading> reading)
    {
        LOCK(m_mutex);
        for (const auto& item : m_items) {
            if (item.coinbase == coinbase && item.budget == budget) return;
        }
        if (m_items.size() >= CAPACITY) m_items.pop_front();
        m_items.push_back({coinbase, budget, std::move(reading)});
    }

private:
    struct Item {
        uint256 coinbase;
        Budget budget;
        std::shared_ptr<const Reading> reading;
    };
    Mutex m_mutex;
    std::deque<Item> m_items GUARDED_BY(m_mutex);
};
} // namespace pgn::core
