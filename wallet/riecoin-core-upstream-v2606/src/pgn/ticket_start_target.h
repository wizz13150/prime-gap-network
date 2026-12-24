// Copyright (c) 2026 The PGN developers. MIT.
// The block whose next target judges every gap of a ticket: the tip when its card started (Alex, 24 Dec 2026).
#pragma once

#include <chain.h>
#include <pgn/gold_chain_rules.h>

#include <algorithm>
#include <limits>
#include <optional>

namespace pgn::core {

// A ticket lasts two hours; its report may wait for a block a while longer. A start signed earlier than this before the
// block that places the report counts as this one: nobody goes further back for a lower target.
inline constexpr int64_t TicketStartReach{10800};

// `placed_parent`: the parent of the block that places the report. `deadline`: the end signed in its reservation.
// The last block, `placed_parent` or below, whose time is not after the start. Empty: the rule does not hold yet for a
// report placed there.
inline std::optional<int32_t> TicketStartBlock(const GoldChainRules& rules, const CBlockIndex& placed_parent,
                                               uint64_t deadline, int64_t two_hours_from = TwoHoursFrom551f12d3)
{
    if (!TicketTargetActive(rules, placed_parent.GetMedianTimePast())) return {};
    const uint64_t issued = ReservationIssued(deadline, two_hours_from);
    const int64_t start = std::max(placed_parent.GetBlockTime() - TicketStartReach,
                                   issued > uint64_t(std::numeric_limits<int64_t>::max()) ? std::numeric_limits<int64_t>::max()
                                                                                         : int64_t(issued));
    const auto* block = &placed_parent;
    while (block->pprev && block->GetBlockTime() > start) block = block->pprev;
    return block->nHeight;
}

} // namespace pgn::core
