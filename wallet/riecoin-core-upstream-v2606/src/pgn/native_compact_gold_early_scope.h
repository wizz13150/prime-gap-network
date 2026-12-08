// MIT. Authenticate the ticket and its audit roles at the challenge anchor.
#pragma once

#include "native_compact_gold_early_wire.h"
#include "native_compact_gold_genesis.h"
#include "native_gold_lease_epoch.h"

namespace pgn::core::compact_gold_audit {

inline bool OpenEarlyGoldAuditAnswers(const uint256& chain, const CBlockIndex& parent)
{
    // This fresh chain starts with the existing open answer rule.
    // Historical Gold keeps its original activation height.
    if (IsPrivateDerivedV4Genesis(chain)) return parent.nHeight >= 0;
    constexpr int32_t first_height{294};
    static const auto gold_testnet = *uint256::FromHex(
        "2a3185e952adac47d6b3859f89ebf5972bfa12ff62a5944f1d61659e2ae1d62b");
    return chain == gold_testnet && parent.nHeight >= first_height - 1;
}

inline bool EarlyGoldAnswerAllowed(const audit_opening_candidate::VerifiedTicketLanes& plan,
                                   const GoldClaim& report, const CScript& actor, bool open_answers)
{
    if (report.lease && actor == report.owner) return true;
    if (plan.Range(actor, 0)) return true;
    // The receipt still requires a valid native signature on the exact slot.
    return open_answers && actor != report.owner && !actor.empty() && !actor.IsUnspendable();
}

inline bool EarlyAuditMatchesPlan(const CCoinsView& view, const CBlockIndex& parent,
    const CBlockIndex& anchor, const NativeRequestHistoryArchive& history,
    const ChainRangePolicy& policy, RequestHistoryArchiveBudget archive, ScriptWorkBudget signatures,
    const EarlyAuditReceipt& receipt, GoldPlanCache& plans, bool open_answers)
{
    if (parent.GetAncestor(anchor.nHeight) != &anchor ||
        anchor.GetBlockHash() != receipt.challenge_anchor) return false;

    const auto& report = receipt.report;
    // Issuer-free chains have no lease epoch: the plan is read by request. Their
    // challenger rule is not written yet (GoldClaimChallenger refuses without a policy).
    const bool self_reservation = GoldChainRulesFor(policy.Chain()).SelfReservation();
    const auto reference = report.lease && !self_reservation ? report.lease->epoch : std::nullopt;
    const auto read_lease_policy = [&](const CBlockIndex& target) {
        if (self_reservation) return GoldLeasePolicyState{true, {}};
        return reference
            ? ReadGoldLeasePolicyByIdentityAt(view, parent, target, reference->identity, history, policy, archive, signatures)
            : ReadGoldLeasePolicyAt(view, parent, target, history, policy, archive, signatures);
    };
    const auto active = read_lease_policy(parent);
    const auto challenged = read_lease_policy(anchor);
    const auto* plan = reference
        ? ReadGoldLeaseCarrierPlan(view, parent, anchor, challenged, history, policy, archive, signatures, plans)
        : ReadGoldPlanForRequest(view, parent, anchor, history, archive, policy,
            signatures, report.range, report.request, plans);
    if (!plan || !active.available || !challenged.available || parent.nHeight >= plan->LastReportHeight() ||
        !VerifyAssignedGoldClaim(report,*plan,active.Policy(),signatures) ||
        plan->RequestIdentity(report.range) != report.request ||
        !GoldClaimChallenger(report,*plan,challenged.Policy(),receipt.challenger)) return false;
    return std::ranges::all_of(receipt.auditors, [&](const CScript& actor) {
        return EarlyGoldAnswerAllowed(*plan, report, actor, open_answers);
    });
}

} // namespace pgn::core::compact_gold_audit
