// MIT. Which report deposits the next block may include. Shared by block validation and by the
// RPC a block builder asks first, so one refused ticket never costs the block that would carry it.
#pragma once

#include <pgn/native_autonomous_deposits.h>
#include <pgn/native_compact_gold_claim.h>
#include <pgn/native_compact_gold_early_scope.h>
#include <pgn/native_compact_gold_genesis.h>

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

// The payable gaps of a report: carried when the rule asks for them and only then, each one found again here.
inline bool PayableGapsAdmitted(const GoldChainRules& rules, const RangePoolDefinition& pool, const AutonomousDeposit& deposit)
{
    const auto& report = deposit.report;
    return PayableGapsCarried(rules, report.lease->deadline) == deposit.gaps.has_value() &&
           (!deposit.gaps || VerifyPayableGaps(*deposit.gaps, TicketRangeStart(pool, report.range), pool.width));
}

// A ticket without a Gold is included once on a branch, and never after its audit.
inline bool AutonomousTicketIncluded(const CCoinsView& view, const uint256& chain, const GoldClaim& report)
{
    return view.GetPgnFact(AutonomousTicketDepositKey(chain, report)) ||
           view.GetPgnFact(EarlyReportAuditKey(chain, TicketAuditSubject(report.request, report.owner)));
}

} // namespace pgn::core::compact_gold_audit
