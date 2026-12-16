// MIT. Native plan and deterministic challenge validation of compact Gold proofs.
#pragma once

#include "native_compact_gold_audit_anchors.h"

#include <pgn/gold_chain_rules.h>
#include <pgn/native_ticket_lanes.h>

namespace pgn::core::compact_gold_audit {

inline Hash ToHash(const uint256& value)
{
    Hash bytes;
    std::copy(value.begin(),value.end(),bytes.begin());
    return bytes;
}

struct VerifiedLaneReceipt {
    VerifiedReceipt proof;
    NativeReportAudit report;
};

// The lane is itself derived from a commitment in this native branch.
// This validates one claim and constructs its replayable state. The caller
// publishes only after the entire batch and the native settlement plan pass.
inline std::optional<VerifiedLaneReceipt> VerifyLaneReceipt(const CCoinsView& view,
    const CBlockIndex& tip, const CBlockIndex& parent, const NativeRequestHistoryArchive& archive,
    RequestHistoryArchiveBudget archive_budget, ScriptWorkBudget signatures, const ChainRangePolicy& policy,
    const audit_opening_candidate::VerifiedTicketLanes& lane, const NativeAuditLedger& ledger,
    const ReceiptEntry& entry)
{
    const auto& chain = policy.Chain();
    // This older coinbase-output format has no autonomous proofs. The
    // inclusion height governs even if the receipt itself arrives later.
    if (AutonomousAuditsActive(GoldChainRulesFor(chain), entry.report_height) ||
        chain != ledger.audit_chain || chain != lane.Chain() ||
        !ChainRangePolicyOnBranch(view,tip,policy) || ledger.contains(entry.request) ||
        parent.nHeight == std::numeric_limits<int32_t>::max() ||
        entry.report_height <= lane.AnchorHeight() || entry.report_height > lane.LastReportHeight() ||
        lane.Range(entry.owner,entry.round) != std::optional{entry.range} ||
        lane.RequestIdentity(entry.range) != entry.request) return {};
    const auto* plan = parent.GetAncestor(lane.AnchorHeight());
    if (!plan || !plan->phashBlock || plan->GetBlockHash() != lane.Anchor()) return {};
    for (const auto& auditor : entry.auditors) {
        if (!lane.Range(auditor,0) && !NativeAuditEligible(ledger,auditor)) return {};
    }
    const auto anchors = ReadBranchAnchors(view,tip,parent,archive,archive_budget,entry);
    if (!anchors) return {};

    const auto& pool = policy.Definition();
    if (Integer{entry.range} >= pool.slots) return {};
    const Integer start = pool.origin + pool.width*entry.range;
    Integer end = start + pool.width;
    if (pool.limit && end > *pool.limit) end = *pool.limit;
    if (end <= start) return {};

    const auto sampled = NativeAuditPartitions<SamplesPerSlot>(uint256{entry.proof.count_root},anchors->seed_material);
    Partitions partitions;
    for (size_t slot = 0; slot < SlotCount; ++slot) {
        for (size_t index = 0; index < SamplesPerSlot; ++index)
            partitions[slot][index] = static_cast<uint8_t>(sampled[slot][index]);
    }
    const bool allow_self = NativeAuditRecheckAt(ledger,entry.seed_height) &&
        entry.seed_height >= ledger.audit_operator_rules->activation_height;
    const AuditContext context{{ToHash(chain),ToHash(entry.request)},ToHash(anchors->report_parent),
        ToHash(anchors->report_block),ToHash(anchors->seed_block),anchors->report_root,
        entry.report_height,entry.seed_height,entry.owner,entry.auditors,
        ToHash(NativeAuditOperator(ledger,entry.owner)),
        {ToHash(NativeAuditOperator(ledger,entry.auditors[0])),ToHash(NativeAuditOperator(ledger,entry.auditors[1]))},
        partitions,allow_self};
    const auto proof = VerifyReceipt(entry.proof,context,signatures);
    if (!proof) return {};

    const auto ticket = lane.TicketIdentity(entry.range);
    const auto report = ReportIdentity(context.report,entry.proof.count_root,entry.proof.scientific_root);
    NativeReportAudit projected{ConfirmedNativeReport{
        NativeReportCommitment{entry.request,ticket,uint256{report},lane.Anchor(),entry.proof.owner_signature},
        anchors->report_block,entry.report_height},entry.owner,{ToHash(ticket),start,end-start,PartitionCount}};
    projected.planned_lane = lane.AnchorHeight();
    projected.details_root = entry.proof.scientific_root;
    for (size_t slot = 0; slot < SlotCount; ++slot) {
        NativeAuditJob job{entry.auditors[slot],0,entry.seed_height,parent.nHeight+1};
        job.stage = NativeAuditJob::Passed;
        job.passed_height = parent.nHeight+1;
        job.verified_gold_partitions = sampled[slot];
        projected.jobs[slot] = std::move(job);
    }
    if (!NativeAuditReportQualified(ledger,projected)) return {};
    return VerifiedLaneReceipt{*proof,std::move(projected)};
}

} // namespace pgn::core::compact_gold_audit

