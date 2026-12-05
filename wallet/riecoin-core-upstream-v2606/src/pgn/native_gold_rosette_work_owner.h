// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <pgn/candidate_block_science.h>
#include <pgn/native_gold_rosette_ordered.h>

#include <cassert>
#include <memory>

class ChainstateManager;

namespace pgn::core {

// Keep the runtime with the node's existing native-science options. Neither
// the consensus budget nor the chainstate manager's object layout changes.
struct NativeGoldRosetteBudgetDisposer {
    struct Owner {
        NativeGoldRosetteWork work;
        const ChainstateManager* chainman{};
    };
    std::shared_ptr<Owner> owner;

    void operator()(const NativeBlockScienceBudget* budget) const noexcept
    {
        // Also drain if node construction failed, before weak copies expire.
        owner->work.Stop();
        delete budget;
    }
};

inline auto AttachNativeGoldRosetteWork(const NativeBlockScienceBudget& budget)
{
    auto owner = std::make_shared<NativeGoldRosetteBudgetDisposer::Owner>();
    return std::shared_ptr<const NativeBlockScienceBudget>(
        new NativeBlockScienceBudget(budget), NativeGoldRosetteBudgetDisposer{std::move(owner)});
}

inline void BindNativeGoldRosetteWork(const std::shared_ptr<const NativeBlockScienceBudget>& budget,
                                    const ChainstateManager& chainman)
{
    if (auto* disposer = std::get_deleter<NativeGoldRosetteBudgetDisposer>(budget)) {
        assert(!disposer->owner->chainman);
        disposer->owner->chainman = &chainman;
    }
}

inline NativeGoldRosetteWork* NativeGoldRosetteWorkFor(
    const std::shared_ptr<const NativeBlockScienceBudget>& budget, const ChainstateManager& chainman)
{
    const auto* disposer = std::get_deleter<NativeGoldRosetteBudgetDisposer>(budget);
    if (!disposer || disposer->owner->chainman != &chainman) return nullptr;
    return &disposer->owner->work;
}

} // namespace pgn::core
