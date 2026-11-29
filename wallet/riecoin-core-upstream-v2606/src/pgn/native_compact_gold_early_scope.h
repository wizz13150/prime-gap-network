// MIT. Authenticate the ticket and its audit roles at the challenge anchor.
#pragma once

#include "native_compact_gold_early_wire.h"
#include "native_compact_gold_genesis.h"

namespace pgn::core::compact_gold_audit {

inline bool EarlyAuditMatchesPlan(const CCoinsView& view, const CBlockIndex& parent,
    const CBlockIndex& anchor, const NativeRequestHistoryArchive& history,
    const ChainRangePolicy& policy, RequestHistoryArchiveBudget archive, ScriptWorkBudget signatures,
    const EarlyAuditReceipt& receipt, GoldPlanCache& plans)
{
    if (parent.GetAncestor(anchor.nHeight) != &anchor ||
        anchor.GetBlockHash() != receipt.challenge_anchor) return false;

    const auto& report = receipt.report;
    const auto* plan = ReadGoldPlanForRequest(view, parent, anchor, history, archive, policy,
        signatures, report.range, report.request, plans);
    if (!plan || parent.nHeight >= plan->LastReportHeight() ||
        !VerifyAssignedGoldClaim(report,*plan,signatures) ||
        plan->RequestIdentity(report.range) != report.request ||
        receipt.challenger == report.owner || !plan->Range(receipt.challenger, 0)) return false;

    return std::ranges::all_of(receipt.auditors, [&](const CScript& actor) {
        return (report.lease && actor == report.owner) || plan->Range(actor, 0).has_value();
    });
}

} // namespace pgn::core::compact_gold_audit
