// MIT. The winning Gold may publish its own report commitment before its audits.
#pragma once

#include "native_compact_gold_audit_batch.h"
#include "native_compact_gold_early_facts.h"
#include <pgn/gold_chain_rules.h>
#include <pgn/native_gold_lease_epoch.h>
#include <pgn/native_gold_lease_policy.h>
#include <pgn/native_gold_self_reservation.h>

namespace pgn::core::compact_gold_audit {

inline constexpr std::string_view GoldClaimTag{"PGN-GOLD-CLAIM-1"};

inline constexpr std::string_view AssignedGoldClaimTag{"PGN-GOLD-CLAIM-2"};

struct GoldClaim {
    uint256 request;
    uint64_t range{};
    uint32_t round{};
    CScript owner;
    ReportCommitmentProof proof;
    std::optional<GoldClaimLease> lease;
};

inline bool VerifyAssignedGoldClaim(const GoldClaim& claim,
    const audit_opening_candidate::VerifiedTicketLanes& plan, const GoldLeasePolicy* policy, ScriptWorkBudget budget)
{
    // Issuer-free chains: no lease policy, no issuer roster, one canonical round.
    // Every other genesis continues below exactly as before.
    if (const auto rules = GoldChainRulesFor(plan.Chain()); rules.SelfReservation()) {
        return claim.lease && claim.round == 0 && plan.RequestIdentity(claim.range) == claim.request &&
            VerifyGoldSelfReservation(plan.Chain(), rules, claim.request, claim.range, claim.owner, *claim.lease, budget);
    }
    if (policy && policy->epoch.anchor != plan.Anchor()) policy = nullptr;
    if (policy && !policy->Authorizes(plan.Actors())) return false;
    if (!claim.lease) return (!policy || policy->KeepsLegacyLane(plan.LaneIndex(claim.owner))) &&
        plan.Range(claim.owner,claim.round) == std::optional{claim.range};
    const auto& lease = *claim.lease;
    if (lease.epoch) {
        if (!policy || lease.epoch->identity != policy->epoch.identity ||
            lease.epoch->ordinal / policy->epoch.lanes != claim.round) return false;
        const auto assigned = VerifyGoldEpochLease(policy->epoch, plan, lease.epoch->ordinal, claim.owner, lease,
            std::numeric_limits<uint64_t>::max(), budget);
        return assigned && assigned->range == claim.range && assigned->request == claim.request;
    }
    if (policy && !policy->AllowsLegacyLease(claim.request, lease, plan.LaneIndex(lease.issuer))) return false;
    const GoldTicketAssignment assignment{claim.request,claim.range,lease.deadline,
        claim.owner,lease.issuer,lease.generation};
    return UsesGoldTestnet(plan.Chain()) &&
        plan.Range(lease.issuer,claim.round) == std::optional{claim.range} &&
        VerifyGoldTicketAssignment(plan.Chain(),plan.Anchor(),std::numeric_limits<uint64_t>::max(),
            plan.Actors(),assignment,lease.signature,budget);
}

inline bool GoldClaimChallenger(const GoldClaim& claim, const audit_opening_candidate::VerifiedTicketLanes& plan,
    const GoldLeasePolicy* policy, const CScript& challenger)
{
    if (challenger == claim.owner) return false;
    if (!claim.lease || !claim.lease->epoch) return plan.Range(challenger, 0).has_value();
    return policy && policy->epoch.anchor == plan.Anchor() && policy->Authorizes(plan.Actors()) &&
        policy->epoch.identity == claim.lease->epoch->identity &&
        std::ranges::find(policy->epoch.issuers, challenger) != policy->epoch.issuers.end();
}

inline bool ValidGoldClaimShape(const GoldClaim& claim, ScriptWorkBudget budget)
{
    return !claim.request.IsNull() && !claim.owner.empty() && !claim.owner.IsUnspendable() &&
        claim.owner.size() <= budget.script_bytes && wire_detail::ReportProofShape(claim.proof,budget);
}

inline std::optional<CScript> BuildGoldClaimScript(const GoldClaim& claim, WireBudget budget)
{
    if (!ValidGoldClaimShape(claim,budget.scripts)) return {};
    DataStream stream;
    stream << claim.request << claim.range << claim.round << claim.owner;
    wire_detail::WriteReportProof(stream,claim.proof);
    if (claim.lease) {
        const auto& lease = *claim.lease;
        if (lease.issuer.empty() || lease.issuer.size() > budget.scripts.script_bytes ||
            lease.signature.empty() || lease.signature.size() > budget.scripts.signature_bytes) return {};
        WriteGoldClaimLease(stream,lease);
    }
    if (stream.size() > budget.payload_bytes) return {};
    const auto* data = reinterpret_cast<const uint8_t*>(stream.data());
    const auto tag = claim.lease ? AssignedGoldClaimTag : GoldClaimTag;
    return CScript{} << OP_RETURN << std::vector<uint8_t>{tag.begin(),tag.end()}
                      << std::vector<uint8_t>{data,data+stream.size()};
}

inline bool HasGoldClaim(const CTransaction& coinbase)
{
    for (const auto& output : coinbase.vout) {
        CScript::const_iterator cursor;
        opcodetype op;
        if (wire_detail::IsTag(output.scriptPubKey,cursor,op,GoldClaimTag) ||
            wire_detail::IsTag(output.scriptPubKey,cursor,op,AssignedGoldClaimTag)) return true;
    }
    return false;
}

inline std::optional<GoldClaim> ReadGoldClaim(const CTransaction& coinbase, WireBudget budget)
{
    std::optional<GoldClaim> result;
    for (const auto& output : coinbase.vout) {
        const auto& script = output.scriptPubKey;
        CScript::const_iterator cursor;
        opcodetype op;
        const bool assigned = wire_detail::IsTag(script,cursor,op,AssignedGoldClaimTag);
        if (!assigned && !wire_detail::IsTag(script,cursor,op,GoldClaimTag)) continue;
        const auto tag = assigned ? AssignedGoldClaimTag : GoldClaimTag;
        if (result || output.nValue != 0 || op != tag.size() ||
            (size_t(script.end()-cursor) > budget.payload_bytes &&
             size_t(script.end()-cursor)-budget.payload_bytes > 5)) return {};
        std::vector<uint8_t> payload;
        if (!script.GetOp(cursor,op,payload) || cursor != script.end() || !CheckMinimalPush(payload,op) ||
            payload.empty() || payload.size() > budget.payload_bytes) return {};
        try {
            DataStream stream{std::as_bytes(std::span{payload})};
            GoldClaim claim;
            stream >> claim.request >> claim.range >> claim.round;
            claim.owner = wire_detail::ReadScript(stream,budget.scripts.script_bytes);
            wire_detail::ReadReportProof(stream,claim.proof,budget.scripts);
            if (assigned) claim.lease = ReadGoldClaimLease(stream,budget.scripts);
            if (!stream.empty() || !ValidGoldClaimShape(claim,budget.scripts)) return {};
            result = std::move(claim);
        } catch (const std::ios_base::failure&) {
            return {};
        }
    }
    return result;
}

inline std::optional<uint64_t> GoldPhysicalRange(const RangePoolDefinition& domain, const Integer& start)
{
    // The inverse of TicketRangeStart. A place below the genesis origin belongs to the moved search.
    if (domain.width <= 0 || start < TicketGridOrigin(domain)) return {};
    const bool moved = start < domain.origin;
    const Integer offset = start-(moved ? TicketGridOrigin(domain) : domain.origin);
    if (offset % domain.width != 0) return {};
    const Integer index = offset/domain.width+(moved ? domain.move_from : 0);
    if (!moved && domain.move_from && index >= domain.move_from) return {};
    if (index >= domain.slots || index > std::numeric_limits<uint64_t>::max()) return {};
    return index.convert_to<uint64_t>();
}

// The same "closed" as the common Work window of getpgngoldticketplan:
// a Gold was claimed on the range, or its audit was recorded.
inline bool GoldRangeClosedOnBranch(const CCoinsView& view, const uint256& chain, uint64_t range)
{
    return view.GetPgnFact(GoldPhysicalClaimKey(chain, range)).has_value() ||
        view.GetPgnFact(EarlyGoldAuditRangeKey(chain, range)).has_value();
}

// C7: ranges closed on the branch up to `parent`, when the counted window applies there:
// the fact of `parent` exists and the plan active after it is still the genesis plan
// (a successor plan starts its ranges elsewhere, and its window is read range by range).
inline std::optional<uint64_t> GoldSelfClosedCountAt(const CCoinsView& view, const uint256& chain,
    const CBlockIndex& parent)
{
    if (!parent.phashBlock) return {};
    if (parent.nHeight == 0) return parent.GetBlockHash() == chain ? std::optional<uint64_t>{0} : std::nullopt;
    const auto& hash = parent.GetBlockHash();
    const auto plan = view.GetPgnFact(GoldPlanFactKey(chain, hash));
    const auto state = plan && plan->block == hash ? DecodeGoldPlanState(plan->work, parent.nHeight) : std::nullopt;
    if (!state || state->plan_height != 0) return {};
    const auto closed = view.GetPgnFact(GoldSelfClosedCountKey(chain, hash));
    if (!closed || closed->block != hash) return {};
    return DecodeGoldSelfClosedCount(closed->work);
}

// Frontier rule: the closed count and the highest closed range of the branch at `parent`. Every Gold
// block of such a chain records them (candidate_block_science.cpp), so the walk ends at `parent` itself
// or at the genesis (nothing closed yet). The Gold Testnet accepts only Gold blocks after its genesis
// (NativeGoldOnlyGenesisMarker); a block without Gold, where a chain allows one, records nothing and the
// walk passes it. No value: the block index or a fact of the branch is broken.
inline std::optional<GoldSelfFrontier> GoldSelfFrontierAt(const CCoinsView& view, const uint256& chain,
    const CBlockIndex& parent)
{
    for (const auto* index = &parent; index; index = index->pprev) {
        if (!index->phashBlock) return {};
        const auto& hash = index->GetBlockHash();
        if (index->nHeight == 0) return hash == chain ? std::optional{GoldSelfFrontier{}} : std::nullopt;
        const auto fact = view.GetPgnFact(GoldSelfClosedCountKey(chain, hash));
        if (!fact) continue;
        return fact->block == hash ? DecodeGoldSelfFrontier(fact->work) : std::nullopt;
    }
    return {};
}

// The window of an issuer-free claim at `parent`.
// Frontier rule (rules.self_reach): the range is free and within reach of the highest Gold, in O(1).
// Otherwise the lowest free ranges: O(1) with the count (C7), else range by range. Both give the same
// answer; the count only removes the walk over the closed ranges.
inline bool GoldSelfWindowAdmits(const CCoinsView& view, const uint256& chain, const CBlockIndex& parent,
    uint64_t first, const GoldChainRules& rules, uint64_t range)
{
    if (!TicketRangeOpen(rules, range, parent.nHeight + 1)) return false;
    const auto is_closed = [&](uint64_t value) { return GoldRangeClosedOnBranch(view, chain, value); };
    if (rules.self_reach) {
        const auto frontier = GoldSelfFrontierAt(view, chain, parent);
        return frontier && GoldRangeInReach(first, range, rules.self_reach, *frontier, is_closed(range));
    }
    if (const auto closed = GoldSelfClosedCountAt(view, chain, parent))
        return GoldRangeInCountedSelfWindow(first, range, rules.self_window, *closed, is_closed(range));
    return GoldRangeInSelfWindow(first, range, rules.self_window, is_closed);
}

inline bool VerifyGoldClaim(const GoldClaim& claim, const CCoinsView& view, const CBlockIndex& parent,
    const audit_opening_candidate::VerifiedTicketLanes& plan, const ChainRangePolicy& policy,
    const Hash& report_batch_root, const GoldLeasePolicy* leases, ScriptWorkBudget budget)
{
    if (plan.Chain() != policy.Chain() || !ChainRangePolicyOnBranch(view,parent,policy) ||
        int64_t(parent.nHeight)+1 > plan.LastReportHeight() ||
        plan.RequestIdentity(claim.range) != claim.request ||
        view.GetPgnFact(GoldPhysicalClaimKey(policy.Chain(),claim.range))) return false;
    const auto rules = GoldChainRulesFor(policy.Chain());
    if (rules.SelfReservation() &&
        !GoldSelfWindowAdmits(view, policy.Chain(), parent, plan.FirstOrdinaryRange(), rules,
                              claim.range)) return false;
    if (!VerifyAssignedGoldClaim(claim,plan,leases,budget)) return false;
    const ReportScope scope{ToHash(policy.Chain()),ToHash(claim.request)};
    return VerifyReportCommitment(claim.proof,scope,report_batch_root,parent.GetBlockHash(),claim.owner,budget,
                                  ReportAuditsActive(rules,parent.nHeight+1));
}

} // namespace pgn::core::compact_gold_audit

