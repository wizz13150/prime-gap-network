// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <chain.h>
#include <coins.h>
#include <crypto/common.h>
#include <hash.h>
#include <pgn/gold_chain_rules.h>
#include <uint256.h>

#include <limits>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace pgn::core::compact_gold_audit {
// The Gold target of a ticket is the one its miner saw when the ticket started (Robert, 23 Dec 2026), for its Gold
// and for every colour of rosette: a gap is a Gold at that target or above, a rosette below, never both and never
// neither. The chain keeps no trace of a start: it is the signed deadline less the length of a ticket. The target is
// fixed once, when the report of the ticket enters the chain, and kept as a fact: audits done again, rosettes handed
// over late, a Gold that waits for its block and the later Golds of the same range all read it.
struct GoldTicketTarget {
    int32_t start;   // The block whose child had to meet the target this ticket keeps.
    int32_t placed;  // The block that brought the report of the ticket into the chain.
    bool operator==(const GoldTicketTarget&) const = default;
};

// `audited_request`: the name the audit ledger gives the ticket, its request for a Gold and EarlyReportAuditKey for a
// ticket of a batch.
inline uint256 GoldTicketTargetKey(const uint256& chain, const uint256& audited_request)
{
    return (HashWriter{TaggedHash("PGN/GOLD/TICKET-TARGET/1")} << chain << audited_request).GetHash();
}

inline uint256 EncodeGoldTicketTarget(const GoldTicketTarget& target)
{
    uint256 work;
    work.data()[0] = 1; // A fact is never null.
    WriteLE32(work.data() + 1, uint32_t(target.start));
    WriteLE32(work.data() + 5, uint32_t(target.placed));
    return work;
}

inline std::optional<GoldTicketTarget> DecodeGoldTicketTarget(const uint256& work)
{
    const GoldTicketTarget target{int32_t(ReadLE32(work.data() + 1)), int32_t(ReadLE32(work.data() + 5))};
    if (target.start < 0 || target.start >= target.placed || EncodeGoldTicketTarget(target) != work) return {};
    return target;
}

// The block a ticket started on: the highest one of the branch, at `parent` or below, whose header time is not after
// the start. The header time, because the median time past is the time of five blocks earlier. `parent` is the block
// before the one that brings the report into the chain: a later block changes nothing.
// A ticket already over at `parent` (its signed deadline is before that block's time) started on `parent`: it is
// judged as before this rule. A miner who signs an earlier deadline to choose an easier target is so bound to the
// length of one ticket; a later deadline gains nothing, the start is never above `parent`.
inline const CBlockIndex& GoldTicketStart(const CBlockIndex& parent, std::string_view genesis, uint64_t deadline)
{
    if (deadline > uint64_t(std::numeric_limits<int64_t>::max()) || int64_t(deadline) < parent.GetBlockTime())
        return parent;
    const int64_t start = int64_t(deadline) - ReservedSecondsUntil(genesis, int64_t(deadline));
    const CBlockIndex* block = &parent;
    while (block->pprev && block->GetBlockTime() > start) block = block->pprev;
    return *block;
}

// What a miner needs to seal a report with the target of its ticket (ticket_target in the engine): [header time,
// target] from the oldest block to `tip`. A ticket keeps the target of the last row not dated after its start; one
// that started before the first row is not answered. `read` gives the target the child of a block had to meet. Blocks
// that no start can name are left out (a later block is dated at or before them), and so are the rows that repeat the
// target of the row before them, the tip excepted. `reach`: how many seconds before the tip a running ticket may
// have started.
template <typename ReadTarget>
auto GoldTicketTargetRows(const CBlockIndex& tip, int64_t reach, size_t limit, ReadTarget&& read)
{
    using Target = typename std::invoke_result_t<ReadTarget, const CBlockIndex&>::value_type;
    std::vector<std::pair<int64_t, Target>> newest_first, rows;
    for (const CBlockIndex* block = &tip; block && newest_first.size() < limit; block = block->pprev) {
        if (!newest_first.empty() && block->GetBlockTime() >= newest_first.back().first) continue;
        auto target = read(*block);
        if (!target) break;
        newest_first.emplace_back(block->GetBlockTime(), std::move(*target));
        if (block->GetBlockTime() < tip.GetBlockTime() - reach) break;
    }
    for (size_t i = newest_first.size(); i-- > 0;) {
        if (i && !rows.empty() && rows.back().second == newest_first[i].second) continue;
        rows.push_back(std::move(newest_first[i]));
    }
    return rows;
}

// The target fixed for a ticket when its report entered the chain at `height` or below, read from the facts of the
// branch. `height`: a block read again later, with the facts of the blocks after it in view, reads what it read first.
inline std::optional<GoldTicketTarget> ReadGoldTicketTarget(const CCoinsView& view, const uint256& chain,
                                                            const uint256& audited_request, int32_t height)
{
    const auto fact = view.GetPgnFact(GoldTicketTargetKey(chain, audited_request));
    const auto target = fact ? DecodeGoldTicketTarget(fact->work) : std::nullopt;
    return target && target->placed <= height ? target : std::nullopt;
}

// The target of a ticket whose report is in the chain at `parent` or enters it in the next block: fixed once.
inline GoldTicketTarget GoldTicketTargetAt(const CCoinsView& view, const CBlockIndex& parent, const uint256& chain,
                                           const uint256& audited_request, uint64_t deadline)
{
    if (const auto kept = ReadGoldTicketTarget(view, chain, audited_request, parent.nHeight)) return *kept;
    return {GoldTicketStart(parent, chain.GetHex(), deadline).nHeight, parent.nHeight + 1};
}
} // namespace pgn::core::compact_gold_audit
