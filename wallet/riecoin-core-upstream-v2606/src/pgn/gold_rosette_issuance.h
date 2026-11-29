// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include "gold_rosette_payout.h"
#include <pgn/issuance_chainstate.h>

#include <tuple>

namespace pgn::core {
// Credits already reserved for the three rosette colours. The caller must pass
// the cohort fixed by accepted Gold history and enforce the returned outputs.
inline std::optional<GoldRosettePayout> ApplyGoldRosettePayout(
    IssuanceSnapshot& state, std::span<const GoldRosetteClaim> claims)
{
    if (!state.Valid() || !state.epochs || !state.pools || !state.partition) return {};
    auto next = state;
    auto& epochs = *next.epochs;
    auto& ordinary = *next.partition;
    const auto payout = QuoteGoldRosettePayout({epochs.silver, epochs.bronze, epochs.red}, claims);
    if (!payout || payout->paid > next.pools->near_miss ||
        payout->paid > next.promised || payout->paid > ordinary.ordinary_promised) return {};

    next.pools->near_miss -= payout->paid;
    std::tie(epochs.silver, epochs.bronze, epochs.red) =
        std::tie(payout->carried[0], payout->carried[1], payout->carried[2]);
    next.promised -= payout->paid;
    next.minted += payout->paid;
    ordinary.ordinary_promised -= payout->paid;
    ordinary.ordinary_minted += payout->paid;
    if (!next.Valid()) return {};
    state = std::move(next);
    return payout;
}
}
