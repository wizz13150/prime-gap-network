// MIT. Historical audit rows derived from verified early Gold receipts.
#pragma once

#include "native_compact_gold_early_wire.h"

namespace pgn::core::compact_gold_audit {

// Both receipt formats reach this point only after branch and range validation.
inline void ProjectVerifiedJobs(NativeReportAudit& result, const EarlyAuditReceipt& receipt,
    const VerifiedEarlyReceiptProof& proof, int32_t challenge_height, int32_t carrier_height)
{
    const auto& claim = receipt.report;
    result.compact_gold_proof = true;
    result.details_root = claim.proof.scientific_root;
    for (size_t slot = 0; slot < SlotCount; ++slot) {
        NativeAuditJob job{receipt.auditors[slot], 0, challenge_height + 1, carrier_height};
        job.stage = NativeAuditJob::Passed;
        job.passed_height = carrier_height;
        job.verified_gold_partitions.emplace();
        std::ranges::copy(proof.indices[slot], job.verified_gold_partitions->begin());
        result.jobs[slot] = std::move(job);
    }
}

inline std::optional<NativeReportAudit> ProjectVerifiedEarlyReceipt(
    const EarlyAuditReceipt& receipt, const VerifiedEarlyReceiptProof& proof,
    const ChainRangePolicy& policy, const CBlockIndex& carrier, const CBlockIndex& challenge)
{
    if (carrier.nHeight <= 0 || !carrier.phashBlock || !challenge.phashBlock ||
        challenge.nHeight >= carrier.nHeight || carrier.GetAncestor(challenge.nHeight) != &challenge ||
        challenge.GetBlockHash() != receipt.challenge_anchor) return {};

    const auto& claim = receipt.report;
    const auto& domain = policy.Definition();
    if (Integer{claim.range} >= domain.slots) return {};
    const Integer start = domain.origin + domain.width * claim.range;
    Integer end = start + domain.width;
    if (domain.limit && end > *domain.limit) end = *domain.limit;
    if (end <= start) return {};

    const auto ticket = (HashWriter{TaggedHash("PGN/TICKET-LANE-TICKET/1")} << claim.request).GetHash();
    const auto identity = ReportIdentity({ToHash(policy.Chain()), ToHash(claim.request)},
        claim.proof.count_root, claim.proof.scientific_root);
    NativeReportAudit result{ConfirmedNativeReport{
        NativeReportCommitment{claim.request, ticket, uint256{identity},
            receipt.challenge_anchor, claim.proof.owner_signature},
        carrier.GetBlockHash(), carrier.nHeight},
        claim.owner, {ToHash(ticket), start, end - start, PartitionCount}};
    ProjectVerifiedJobs(result, receipt, proof, challenge.nHeight, carrier.nHeight);
    return result;
}

} // namespace pgn::core::compact_gold_audit
