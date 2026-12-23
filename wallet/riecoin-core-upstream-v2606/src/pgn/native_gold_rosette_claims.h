// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include "gold_rosette_claim_wire.h"
#include "gold_rosette_fact.h"
#include "gold_rosette_report.h"
#include "native_gold_rosette_ordered.h"

#include <chain.h>
#include <coins.h>
#include <pgn/chain_science_policy.h>
#include <pgn/gold_ticket_target.h>
#include <pgn/native_report_audit.h>
#include <pgn/request_history_archive.h>

#include <set>

namespace pgn::core {
// The caller supplies the ledger already checked at the candidate parent and
// resolves the native science policy at the parent of the report carrier.
// `view` holds the facts of `parent`, or of its child when that child's own claims are read again to be paid.
template <typename ReadSciencePolicy>
std::optional<std::vector<VerifiedGoldRosetteClaim>> VerifyNativeGoldRosetteClaims(
    const CCoinsView& view, const CTransaction& coinbase, const CBlockIndex& parent, const NativeAuditLedger& audits,
    GoldRosetteClaimBudget budget, ReadSciencePolicy&& read_science_policy, NativeGoldRosetteWork* work = nullptr)
{
    auto encoded = ReadGoldRosetteOutputs(coinbase, budget);
    if (!encoded) return {};
    if (encoded->empty()) return std::vector<VerifiedGoldRosetteClaim>{};
    const auto* genesis = parent.GetAncestor(0);
    if (!genesis || !genesis->phashBlock || genesis->GetBlockHash() != audits.audit_chain) return {};

    const auto reports = RosetteReportsAt(audits, parent.nHeight + 1);
    std::map<int32_t, ChainSciencePolicy> policies;
    std::set<uint256> gaps;
    std::vector<VerifiedGoldRosetteClaim> claims;
    claims.reserve(encoded->size());
    struct PreparedClaim {
        ScientificFactContext context;
        const CScript& owner;
    };
    const auto prepare = [&](std::size_t index) -> std::optional<PreparedClaim> {
        const auto& item = (*encoded)[index];
        const auto* found = RosetteReport(reports, item);
        if (!found) return {};
        const auto& audit = *found;
        if (!audit.compact_gold_proof || !NativeAuditReportQualified(audits, audit) ||
            audit.report.commitment.request != item.request || audit.report.height <= 0 ||
            audit.report.height > parent.nHeight) return {};
        const bool early = std::ranges::all_of(audit.jobs, [&](const auto& job) {
            return job && job->passed_height == audit.report.height && job->issued == audit.jobs.front()->issued;
        });
        for (const auto& job : audit.jobs) {
            if (!job || (!early && job->passed_height <= audit.report.height) ||
                job->passed_height > parent.nHeight) return {};
        }
        const auto* carrier = parent.GetAncestor(audit.report.height);
        if (!carrier || !carrier->phashBlock || carrier->GetBlockHash() != audit.report.block ||
            !carrier->pprev || !carrier->pprev->phashBlock) return {};
        const auto* anchored = early ? carrier->GetAncestor(audit.jobs.front()->issued - 1) : carrier->pprev;
        if (!anchored || !anchored->phashBlock ||
            (early && anchored->GetBlockHash() != audit.report.commitment.parent)) return {};
        // A rosette is a gap under the Gold target of its ticket: the one fixed when the report entered the chain,
        // or, for a ticket older than that rule, the one of the block its audit was taken on.
        const auto ticket = compact_gold_audit::ReadGoldTicketTarget(view, audits.audit_chain, item.request,
                                                                     audit.report.height);
        const auto* judged = ticket ? parent.GetAncestor(ticket->start) : anchored;
        if (!judged || !judged->phashBlock) return {};
        const auto& report_parent = *judged;
        auto policy = policies.find(report_parent.nHeight);
        if (policy == policies.end()) {
            auto resolved = read_science_policy(report_parent);
            if (!resolved || resolved->Chain() != audits.audit_chain || resolved->Genesis() != audits.audit_chain ||
                (!resolved->EffectiveParent().IsNull() &&
                 resolved->EffectiveParent() != report_parent.GetBlockHash())) return {};
            policy = policies.emplace(report_parent.nHeight, std::move(*resolved)).first;
        }
        const auto& science = policy->second.Definition();
        if (science.segments != audit.range.segments) return {};
        return PreparedClaim{{audits.audit_chain, audit.range, *audit.details_root, science.evidence, science.proof},
                             audit.owner};
    };
    const auto verify = [&](std::size_t index, const PreparedClaim& prepared) {
        const auto& item = (*encoded)[index];
        return VerifyGoldRosetteClaimProof(item.request, prepared.context, item, prepared.owner);
    };
    const auto consume = [&](std::size_t index, std::optional<GoldRosetteClaim> checked) {
        if (!checked || !gaps.insert(checked->gap_id).second) return false;
        claims.push_back({(*encoded)[index].request, std::move(*checked)});
        return true;
    };
    if (!VerifyNativeGoldRosetteInOrder(encoded->size(), work, prepare, verify, consume)) return {};
    return claims;
}

// Only the immediately preceding Gold block can define the group paid now.
// Its local fact marker is rebuilt on connection and disappears on rewind.
// Empty groups avoid loading the parent body altogether.
template <typename ReadSciencePolicy>
std::optional<std::vector<GoldRosetteClaim>> ReadNativeGoldRosetteSettlement(
    const CCoinsView& view, const CBlockIndex& parent, const NativeRequestHistoryArchive& history,
    RequestHistoryArchiveBudget history_budget, const NativeAuditLedger& audits,
    GoldRosetteClaimBudget budget, ReadSciencePolicy&& read_science_policy, NativeGoldRosetteWork* work = nullptr)
{
    const auto head = view.GetPgnFactHead();
    if (!head || !head->Valid() || !parent.phashBlock || head->tip != parent.GetBlockHash() ||
        view.GetBestBlock() != head->tip || head->chain != audits.audit_chain) return {};
    const auto root = view.GetPgnFact(GoldRosetteCohortKey(*head));
    if (!root) return std::vector<GoldRosetteClaim>{};
    if (root->block != head->tip || !parent.pprev || !parent.IsValid(BLOCK_VALID_SCRIPTS)) return {};
    const auto stored = history.Load(view, parent, parent.nHeight, history_budget).block;
    if (!stored || !stored->Coinbase() || stored->Block() != head->tip || stored->Chain() != head->chain) return {};
    const auto claims = VerifyNativeGoldRosetteClaims(view, *stored->Coinbase(), *parent.pprev, audits, budget,
                                                      std::forward<ReadSciencePolicy>(read_science_policy), work);
    if (!claims || !MatchesGoldRosetteCohort(*head, *claims, root)) return {};
    std::vector<GoldRosetteClaim> settlement;
    settlement.reserve(claims->size());
    for (const auto& claim : *claims) settlement.push_back(claim.claim);
    return settlement;
}
}
