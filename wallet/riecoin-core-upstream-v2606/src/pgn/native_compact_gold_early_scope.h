// MIT. Authenticate the ticket and its audit roles at the challenge anchor.
#pragma once

#include "native_compact_gold_early_wire.h"
#include "native_compact_gold_genesis.h"
#include "native_gold_lease_epoch.h"
#include "native_gold_open_audit.h"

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

inline bool SameGoldReport(const GoldClaim& claimed, const GoldClaim& audited)
{
    if (claimed.request != audited.request || claimed.range != audited.range || claimed.round != audited.round ||
        claimed.owner != audited.owner || claimed.proof.count_root != audited.proof.count_root ||
        claimed.proof.scientific_root != audited.proof.scientific_root ||
        claimed.lease.has_value() != audited.lease.has_value()) return false;
    return !claimed.lease || GoldClaimLeaseBinding(*claimed.lease) == GoldClaimLeaseBinding(*audited.lease);
}

// Issuer-free chains: the claim is already on this branch, in the block just
// before the anchor (the beacon), with the same report; the two answers come
// from drawn authors (native_gold_open_audit.h). Reads the coinbases of the
// GoldAuditWorkBlocks blocks before the claim.
inline bool OpenEarlyAuditMatchesChain(const CCoinsView& view, const CBlockIndex& parent,
    const CBlockIndex& anchor, const NativeRequestHistoryArchive& history, const ChainRangePolicy& policy,
    RequestHistoryArchiveBudget archive, ScriptWorkBudget signatures, const EarlyAuditReceipt& receipt)
{
    const auto& report = receipt.report;
    const auto& chain = policy.Chain();
    const auto* claimed_at = anchor.pprev;
    const auto fact = view.GetPgnFact(GoldPhysicalClaimKey(chain, report.range));
    if (!claimed_at || !claimed_at->phashBlock || !fact || fact->block != claimed_at->GetBlockHash() ||
        parent.nHeight < anchor.nHeight) return false;
    const WireBudget wire{MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR, 1, signatures};
    const auto carrier = history.Load(view, parent, claimed_at->nHeight, archive).block;
    if (!carrier || !carrier->Coinbase()) return false;
    const auto claimed = ReadGoldClaim(*carrier->Coinbase(), wire);
    if (!claimed || !SameGoldReport(*claimed, report)) return false;
    std::vector<GoldWorkEntry> entries;
    for (int32_t height = std::max<int32_t>(1, claimed_at->nHeight - GoldAuditWorkBlocks);
         height < claimed_at->nHeight; ++height) {
        const auto block = history.Load(view, parent, height, archive).block;
        if (!block || !block->Coinbase()) return false;
        if (const auto gold = ReadGoldClaim(*block->Coinbase(), wire)) entries.push_back({gold->owner, block->Block()});
    }
    const auto draw = DrawGoldAuditors(entries, anchor.GetBlockHash(), report.owner);
    return GoldOpenAuditorsAllowed(draw, receipt.auditors, receipt.challenger, report.owner,
                                   uint32_t(parent.nHeight - anchor.nHeight));
}

inline bool EarlyAuditMatchesPlan(const CCoinsView& view, const CBlockIndex& parent,
    const CBlockIndex& anchor, const NativeRequestHistoryArchive& history,
    const ChainRangePolicy& policy, RequestHistoryArchiveBudget archive, ScriptWorkBudget signatures,
    const EarlyAuditReceipt& receipt, GoldPlanCache& plans, bool open_answers)
{
    if (parent.GetAncestor(anchor.nHeight) != &anchor ||
        anchor.GetBlockHash() != receipt.challenge_anchor) return false;

    const auto& report = receipt.report;
    // Issuer-free chains have no lease epoch: the plan is read by request, and
    // the audit roles are drawn (OpenEarlyAuditMatchesChain) instead of enrolled.
    const auto rules = GoldChainRulesFor(policy.Chain());
    const bool self_reservation = rules.SelfReservation();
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
        plan->RequestIdentity(report.range) != report.request) return false;
    if (self_reservation) {
        return OpenGoldAudits(rules) &&
            OpenEarlyAuditMatchesChain(view, parent, anchor, history, policy, archive, signatures, receipt);
    }
    if (!GoldClaimChallenger(report,*plan,challenged.Policy(),receipt.challenger)) return false;
    return std::ranges::all_of(receipt.auditors, [&](const CScript& actor) {
        return EarlyGoldAnswerAllowed(*plan, report, actor, open_answers);
    });
}

} // namespace pgn::core::compact_gold_audit
