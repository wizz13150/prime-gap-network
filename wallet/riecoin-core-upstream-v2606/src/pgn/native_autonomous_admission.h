// MIT. Which report deposits the next block may include. Shared by block validation and by the
// RPC a block builder asks first, so one refused ticket never costs the block that would carry it.
#pragma once

#include <pgn/native_autonomous_deposits.h>
#include <pgn/native_compact_gold_claim.h>
#include <pgn/native_compact_gold_early_scope.h>
#include <pgn/native_compact_gold_genesis.h>
#include <sync.h>

#include <algorithm>
#include <set>
#include <utility>

namespace pgn::core::compact_gold_audit {

// The assignment of one report on this branch: its range is open, its plan is live and its signed hour matches.
template <typename Budget>
inline bool AutonomousReportAssigned(const CCoinsView& view, const CBlockIndex& parent,
    const NativeRequestHistoryArchive& history, const GoldChainRules& rules, const ChainRangePolicy& ranges,
    const Budget& budget, GoldPlanCache& plans, const GoldClaim& report)
{
    const auto& chain = ranges.Chain();
    const auto& pool = ranges.Definition();
    if (!rules.SelfReservation() || report.range >= pool.slots ||
        (pool.limit && TicketRangeStart(pool, report.range) >= *pool.limit)) return false;
    const auto* plan = ReadGoldPlanForRequest(view, parent, parent, history, budget.schedule.archive,
        ranges, budget.signature, report.range, report.request, plans);
    return plan && plan->Chain() == chain && parent.nHeight < plan->LastReportHeight() &&
           GoldSelfWindowAdmits(view, chain, parent, plan->FirstOrdinaryRange(), rules, report.range) &&
           VerifyAssignedGoldClaim(report, *plan, nullptr, budget.signature);
}

// The reports whose gaps this node has found again last. A miner asks for them at each new tip, then its block holds them:
// one look is enough, a list and its place never change under the root their owner signed.
class VerifiedPayableGaps {
public:
    static constexpr size_t GENERATION{4096};
    template <typename Verify>
    bool Check(const uint256& list, Verify&& verify)
    {
        {
            LOCK(m_mutex);
            if (m_recent.contains(list) || m_older.contains(list)) return true;
        }
        if (!verify()) return false;
        LOCK(m_mutex);
        if (m_recent.size() >= GENERATION) m_older = std::exchange(m_recent, {});
        m_recent.insert(list);
        return true;
    }
    static VerifiedPayableGaps& Instance()
    {
        static VerifiedPayableGaps kept;
        return kept;
    }

private:
    Mutex m_mutex;
    std::set<uint256> m_recent GUARDED_BY(m_mutex), m_older GUARDED_BY(m_mutex);
};

// The payable gaps of a report: carried when the rule asks for them and only then, each one found again here.
inline bool PayableGapsAdmitted(const GoldChainRules& rules, const RangePoolDefinition& pool, const AutonomousDeposit& deposit)
{
    const auto& report = deposit.report;
    if (PayableGapsCarried(rules, report.lease->deadline) != deposit.gaps.has_value()) return false;
    if (!deposit.gaps) return true;
    const Integer start = TicketRangeStart(pool, report.range);
    const Integer width = pool.limit ? std::min<Integer>(pool.width, *pool.limit - start) : pool.width;
    const auto wire = EncodePayableGaps(*deposit.gaps);
    if (!wire) return false;
    const auto list = (HashWriter{TaggedHash("PGN/GOLD/VERIFIED-GAPS/1")} << report.range << start.str() << width.str() << *wire).GetHash();
    return VerifiedPayableGaps::Instance().Check(list, [&] { return VerifyPayableGaps(*deposit.gaps, start, width); });
}

// A ticket without a Gold is included once on a branch, and never after its audit.
inline bool AutonomousTicketIncluded(const CCoinsView& view, const uint256& chain, const GoldClaim& report)
{
    return view.GetPgnFact(AutonomousTicketDepositKey(chain, report)) ||
           view.GetPgnFact(EarlyReportAuditKey(chain, TicketAuditSubject(report.request, report.owner)));
}

} // namespace pgn::core::compact_gold_audit
