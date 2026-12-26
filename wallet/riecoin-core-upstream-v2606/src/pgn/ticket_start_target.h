// Copyright (c) 2026 The PGN developers. MIT.
// The block whose next target judges every gap of a ticket: the tip when its card started (Alex, 24 Dec 2026).
#pragma once

#include <chain.h>
#include <pgn/gold_chain_rules.h>

#include <algorithm>
#include <compare>
#include <limits>
#include <optional>

namespace pgn::core {

// A ticket lasts two hours; its report may wait for a block a while longer. A start signed earlier than this before the
// block that places the report counts as this one: nobody goes further back for a lower target.
inline constexpr int64_t TicketStartReach{10800};

// Six Golds an hour leave 45 minutes without a block once in ninety times. Beyond, the time without a block counts in the
// rate, five minutes at a time (Alex, 26 Dec 2026: a large miner leaves, the others must not wait for hours).
inline constexpr int64_t TicketWaitFrom{2700}, TicketWaitStep{300};

// The last block whose time is not after the start of a ticket, and the seconds beyond TicketWaitFrom it had waited.
struct TicketStart {
    int32_t height;
    int64_t waited{};
    auto operator<=>(const TicketStart&) const = default;
};

// `placed_parent`: the parent of the block that places the report, and `placed_time` the time of that block: a start
// signed after it waited no longer. `deadline`: the end signed in its reservation. Empty: the rule does not hold yet for
// a report placed there.
inline std::optional<TicketStart> TicketStartOf(const GoldChainRules& rules, const CBlockIndex& placed_parent, int64_t placed_time,
                                                uint64_t deadline, int64_t two_hours_from = TwoHoursFrom551f12d3)
{
    if (!TicketTargetActive(rules, placed_parent.GetMedianTimePast())) return {};
    const uint64_t issued = ReservationIssued(deadline, two_hours_from);
    const int64_t start = std::max(placed_parent.GetBlockTime() - TicketStartReach,
                                   issued > uint64_t(std::numeric_limits<int64_t>::max()) ? std::numeric_limits<int64_t>::max()
                                                                                         : int64_t(issued));
    const auto* block = &placed_parent;
    while (block->pprev && block->GetBlockTime() > start) block = block->pprev;
    const int64_t wait = std::min(start, placed_time) - block->GetBlockTime() - TicketWaitFrom;
    if (wait <= 0 || !SettledTargetActive(rules, block->GetMedianTimePast())) return TicketStart{block->nHeight};
    return TicketStart{block->nHeight, wait - wait % TicketWaitStep};
}

} // namespace pgn::core
