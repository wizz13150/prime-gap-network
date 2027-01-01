#pragma once
#include "native_compact_gold_kzg_preview.h"
#include "native_report_audit.h"
#include "native_compact_gold_early_facts.h"
#include "native_compact_gold_early_scope.h"
#include "branch_index.h"
#include "recent_readings.h"
#include <validation.h>

namespace pgn::core::compact_gold_audit::kzg_preview {


struct VerifiedPrivateGoldReceipt {
    CompactEarlyReceipt receipt;
    VerifiedEarlyReceiptProof proof;
};

// The audits that the last coinbases carry in their witness, made ready before the block is judged. Kept under the
// witness hash of the coinbase, which covers all of it, and only when everything that depends on those bytes alone was
// checked for every audit: one canonical batch in its order, the owner's signature, the sample and both signed
// answers. What depends on the chain is judged afterwards, every time.
inline RecentReadings<WireBudget, std::vector<VerifiedPrivateGoldReceipt>>& ReadyReceipts()
{
    static RecentReadings<WireBudget, std::vector<VerifiedPrivateGoldReceipt>> readings;
    return readings;
}

// `checked`: the sample of an audit from ReadyReceipts.
inline std::optional<VerifiedPrivateGoldReceipt> JudgePrivateGoldReceipt(const CompactEarlyReceipt& receipt_read,
        const VerifiedEarlyReceiptProof* checked,
        const CBlockIndex& parent,const ChainstateManager& manager,const CCoinsView& view,
        const NativeRequestHistoryArchive& history,const ChainRangePolicy& ranges,GoldPlanCache& plans)
{
    if (!manager.m_options.pgn_candidate_science_budget) return {};
    const auto& chain=manager.GetConsensus().hashGenesisBlock;
    if (chain!=ranges.Chain() || !NativeArchiveFreeGold(chain)) return {};
    const auto& policy=*manager.m_options.pgn_candidate_science_budget;
    const auto* receipt=&receipt_read;
    const auto& terms=receipt->terms;
    // The anchor as the parent's own branch holds it: a side parent stands on copies (branch_index.h).
    const auto* anchor=BranchIndex(parent,manager.m_blockman.LookupBlockIndex(terms.challenge_anchor));
    if (!anchor) return {};
    // The block before this beacon placed the report, or the anchor itself once the audits open on the report's
    // own block (AuditClaimBlocks). An older report can still settle under its own rules after activation, even in
    // a mixed batch. On the one chain that opens audits on the report's block, autonomous audits run from block 1:
    // both readings of the switch height give the same answer here.
    const auto rules = GoldChainRulesFor(chain);
    const auto& report=terms.report;
    const bool ticket = report.proof.report_index != 0 || !report.proof.report_path.empty();
    // An audit taken before its report was in a block (PriorAnchorAllowed, Alex 16 Dec 2026): the anchor is the
    // tip its auditor read, and the block that holds the report is read from the report's own fact.
    const CBlockIndex* prior_claim{nullptr};
    if (rules.prior_anchor_from > 0) {
        const auto fact = ticket ? view.GetPgnFact(AutonomousTicketDepositKey(chain, report))
                                 : view.GetPgnFact(GoldPhysicalClaimKey(chain, report.range));
        const auto* placed = fact ? BranchIndex(parent, manager.m_blockman.LookupBlockIndex(fact->block)) : nullptr;
        if (placed && placed->pprev &&
            PriorAnchorAllowed(rules, placed->nHeight, anchor->nHeight, placed->pprev->GetBlockTime(),
                               anchor->GetBlockTime())) prior_claim = placed;
    }
    const auto claim_height = prior_claim ? prior_claim->nHeight :
        ClaimAnchorActive(rules, anchor->nHeight) ? anchor->nHeight : anchor->nHeight - 1;
    if (receipt->autonomous.has_value() != AutonomousAuditsActive(rules, claim_height)) return {};
    if (!EarlyAuditMatchesPlan(view,parent,*anchor,history,ranges,policy.schedule.archive,
                               policy.signature,terms,plans,OpenEarlyGoldAuditAnswers(chain,parent),prior_claim))
        return {};
    const ReportScope report_scope{ToHash(chain),ToHash(report.request)};
    const auto identity=ReportIdentity(report_scope,report.proof.count_root,report.proof.scientific_root);
    if (receipt->autonomous) {
        if (!OpenGoldAudits(rules) ||
            (!checked && !VerifyAutonomousReportSignature(chain, report, policy.signature))) return {};
        // The owned batch leaf authenticates the roots but omits the reservation.
        // Match a ticket to its exact deposit. SameGoldReport already does this
        // for the winning claim via ReadOpenReportAudit.
        if (report.proof.report_index != 0 || !report.proof.report_path.empty()) {
            const auto deposit = view.GetPgnFact(AutonomousTicketDepositKey(chain, report));
            const auto claim_blocks = AuditClaimBlocks(*anchor, rules);
            if (!deposit || deposit->work != AutonomousDepositBinding(report) ||
                (prior_claim ? deposit->block != prior_claim->GetBlockHash() :
                std::ranges::none_of(claim_blocks, [&](const CBlockIndex* block) {
                    return block && block->phashBlock && deposit->block == block->GetBlockHash();
                }))) return {};
        }
        if (checked) return VerifiedPrivateGoldReceipt{*receipt, *checked};
        const auto sample = AutonomousSample(chain, terms, identity);
        if (!VerifyAutonomousSampleAnswers(chain, identity, *receipt, sample.indices, policy.signature)) return {};
        return VerifiedPrivateGoldReceipt{*receipt, sample};
    }
    const EarlyAuditScope quote{chain,terms.challenge_anchor,report.request,report.owner,terms.challenger};
    const auto quoted=VerifyEarlyAuditQuote(quote,terms.nonce,uint256{identity},
                                       terms.pledge,report.proof.owner_signature,policy.signature);
    if (!quoted) return {};
    // Issuer-free chains sample from the beacon, not from the challenger's nonce.
    const auto seed=std::optional{GoldAuditSampleSeed(GoldChainRulesFor(chain),*quoted,chain,
                                                       terms.challenge_anchor,report.request,uint256{identity})};
    const auto partitions=NativeAuditPartitions<SamplesPerSlot>(uint256{report.proof.count_root},*seed);
    Partitions indices{};
    for (size_t slot=0;slot<SlotCount;++slot) std::ranges::copy(partitions[slot],indices[slot].begin());
    const auto leaves=VerifyCompactCountOpenings(receipt->sampled_counts,report_scope,indices,report.proof.count_root);
    const SignedAuditScope response{report_scope,ToHash(terms.challenge_anchor),ToHash(*seed),
                                   report.proof.count_root,report.proof.scientific_root};
    if (!leaves || !VerifyEarlySampleAnswers(response,indices,*leaves,terms.auditors,terms.answers,policy.signature))
        return {};
    return VerifiedPrivateGoldReceipt{*receipt, VerifiedEarlyReceiptProof{*seed,indices}};
}

inline std::optional<VerifiedPrivateGoldReceipt> ReadPrivateGoldFixtureWitness(std::span<const uint8_t> payload,
        const CBlockIndex& parent,const ChainstateManager& manager,const CCoinsView& view,
        const NativeRequestHistoryArchive& history,const ChainRangePolicy& ranges,GoldPlanCache& plans)
{
    if (!manager.m_options.pgn_candidate_science_budget) return {};
    const auto& policy=*manager.m_options.pgn_candidate_science_budget;
    const WireBudget limits{policy.maximum_script_bytes,1,policy.signature};
    const auto receipt=DecodeCompactEarlyReceipt(payload,limits);
    if (!receipt) return {};
    const auto canonical=EncodeCompactEarlyReceipt(*receipt,limits);
    if (!canonical || !std::ranges::equal(*canonical,payload)) return {};
    return JudgePrivateGoldReceipt(*receipt,nullptr,parent,manager,view,history,ranges,plans);
}


inline constexpr std::string_view CompactEarlyBatchTag{"PGN-EARLY-BATCH-1"};

inline bool IsCompactEarlyBatch(std::span<const uint8_t> payload)
{
    return payload.size()>=CompactEarlyBatchTag.size() &&
           std::ranges::equal(payload.first(CompactEarlyBatchTag.size()),CompactEarlyBatchTag);
}

inline bool IsCompactEarlyGoldWitness(std::span<const uint8_t> payload)
{
    return IsCompactEarlyReceipt(payload) || IsCompactEarlyBatch(payload);
}

template<class ReadEntry>
inline std::optional<std::vector<VerifiedPrivateGoldReceipt>> ReadPrivateGoldBatchWire(
    std::span<const uint8_t> payload, const ChainstateManager& manager, ReadEntry read_entry)
{
    if (!IsCompactEarlyBatch(payload)) {
        auto single=read_entry(payload);
        if (!single) return {};
        return std::vector<VerifiedPrivateGoldReceipt>{std::move(*single)};
    }
    if (!manager.m_options.pgn_candidate_science_budget || payload.size()>MAX_BLOCK_SERIALIZED_SIZE)
        return {};
    const auto& policy=*manager.m_options.pgn_candidate_science_budget;
    DataStream wire{std::as_bytes(payload.subspan(CompactEarlyBatchTag.size()))};
    try {
        constexpr size_t maximum_receipts=2500;
        const auto size=ReadCompactSize(wire);
        if (size<2 || size>maximum_receipts || size>wire.size()/96) return {};
        std::vector<VerifiedPrivateGoldReceipt> accepted;
        accepted.reserve(size);
        for (size_t index=0; index<size; ++index) {
            const auto item=wire_detail::ReadBytes(wire,policy.maximum_script_bytes);
            auto current=read_entry(item);
            if (!current || (!accepted.empty() &&
                !(accepted.back().receipt.terms.report.request < current->receipt.terms.report.request)))
                return {};
            accepted.push_back(std::move(*current));
        }
        if (wire.empty()) return accepted;
    } catch (const std::ios_base::failure&) {}
    return {};
}

// This is only for history already accepted by consensus. The caller binds
// the bytes to the accepted block's authenticated coinbase before decoding.
inline std::optional<VerifiedPrivateGoldReceipt> DecodeAcceptedGoldHistoryEntry(
    std::span<const uint8_t> payload, const uint256& chain, WireBudget limits)
{
    const auto receipt=DecodeCompactEarlyReceipt(payload,limits);
    if (!receipt) return {};
    const auto& terms=receipt->terms;
    const auto& report=terms.report;
    const auto report_id=ReportIdentity({ToHash(chain),ToHash(report.request)},
                             report.proof.count_root,report.proof.scientific_root);
    if (receipt->autonomous)
        return VerifiedPrivateGoldReceipt{*receipt, AutonomousSample(chain, terms, report_id)};
    const EarlyAuditScope scope{chain,terms.challenge_anchor,report.request,report.owner,terms.challenger};
    const auto seal=EarlyAuditSeal(scope,terms.nonce);
    const auto seed=GoldAuditSampleSeed(GoldChainRulesFor(chain),EarlyAuditSeed(scope,seal,uint256{report_id},terms.nonce),
                                        chain,terms.challenge_anchor,report.request,uint256{report_id});
    const auto partitions=NativeAuditPartitions<SamplesPerSlot>(uint256{report.proof.count_root},seed);
    Partitions indices{};
    for (size_t slot=0;slot<SlotCount;++slot) std::ranges::copy(partitions[slot],indices[slot].begin());
    return VerifiedPrivateGoldReceipt{*receipt,VerifiedEarlyReceiptProof{seed,indices}};
}

inline std::optional<VerifiedPrivateGoldReceipt> DecodeAcceptedGoldHistoryEntry(
    std::span<const uint8_t> payload, const ChainstateManager& manager)
{
    if (!manager.m_options.pgn_candidate_science_budget) return {};
    const auto& budget = *manager.m_options.pgn_candidate_science_budget;
    return DecodeAcceptedGoldHistoryEntry(payload, manager.GetConsensus().hashGenesisBlock,
                                          {budget.maximum_script_bytes, 1, budget.signature});
}

// The fact index records the exact certified range after the normal
// witness verifier accepts this block. It stores no transcript bytes.
inline std::optional<std::vector<EarlyGoldAuditFact>> ReadEarlyGoldFacts(
    const CBlock& block,const uint256& chain,WireBudget budget)
{
    std::vector<EarlyGoldAuditFact> result;
    if (block.vtx.empty() || block.vtx.front()->vin.empty()) return {};
    const auto& stack=block.vtx.front()->vin.front().scriptWitness.stack;
    if (stack.size()!=2 || !IsCompactEarlyGoldWitness(stack[1])) return result;
    const auto record=[&](const CompactEarlyReceipt& decoded) {
        const auto& claim=decoded.terms.report;
        const auto identity=ReportIdentity({ToHash(chain),ToHash(claim.request)},
            claim.proof.count_root,claim.proof.scientific_root);
        EarlyGoldAuditFact fact{claim.range, claim.request, uint256{identity}, {}, {}, claim.owner,
                               decoded.terms.auditors};
        // A ticket without a Gold is recorded under its request and owner (TicketAuditSubject). A Gold never meets
        // that fact: it stays auditable even when its owner's ticket on the same request was audited first.
        fact.batch_member = claim.proof.report_index != 0 || !claim.proof.report_path.empty();
        if (fact.batch_member) fact.leaf = TicketAuditSubject(claim.request, claim.owner);
        if (claim.lease) {
            fact.epoch = claim.lease->epoch;
            fact.lease_binding = GoldClaimLeaseBinding(*claim.lease);
        }
        result.push_back(std::move(fact));
    };
    if (const auto ready=ReadyReceipts().Find(block.vtx.front()->GetWitnessHash().ToUint256(),budget)) {
        result.reserve(ready->size());
        for (const auto& item : *ready) record(item.receipt);
        return result;
    }
    const auto append=[&](std::span<const uint8_t> wire) {
        const auto decoded=DecodeCompactEarlyReceipt(wire,budget);
        if (decoded) record(*decoded);
        return decoded.has_value();
    };
    if (IsCompactEarlyReceipt(stack[1])) return append(stack[1]) ?
        std::optional{std::move(result)} : std::nullopt;
    const auto wire=std::span<const uint8_t>{stack[1]}.subspan(CompactEarlyBatchTag.size());
    DataStream parts{std::as_bytes(wire)};
    try {
        const auto n=ReadCompactSize(parts);
        if (n<2 || n>2500 || n>parts.size()/96) return {};
        result.reserve(n);
        for (size_t i=0;i<n;++i)
            if (!append(wire_detail::ReadBytes(parts,budget.payload_bytes))) return {};
        if (parts.empty()) return result;
    } catch (const std::ios_base::failure&) {}
    return {};
}

// `carrier`: the coinbase whose witness holds `payload`, when it comes from a block.
inline bool VerifyEarlyGoldWitness(std::span<const uint8_t> payload,
        const CBlockIndex& parent,const ChainstateManager& manager,const CCoinsView& view,
        const NativeRequestHistoryArchive& history,const CTransaction* carrier=nullptr)
{
    if (!IsCompactEarlyGoldWitness(payload) || !parent.phashBlock || !manager.m_options.pgn_candidate_science_budget) return false;
    // Some native block admission paths check the same exact witness under
    // the same parent more than once. Retain only a positive identity on the
    // current validation thread, with no receipt or dialogue bytes.
    struct Observation {
        const ChainstateManager* scope;
        uint256 parent, commitment;
        bool operator==(const Observation&) const = default;
    };
    static thread_local std::optional<Observation> last;
    const Observation current{&manager,parent.GetBlockHash(),carrier ? carrier->GetWitnessHash().ToUint256() :
        (HashWriter{TaggedHash("PGN/GOLD/AUDIT-WITNESS/1")} << payload).GetHash()};
    if (last==current) return true;
    const auto& budget=*manager.m_options.pgn_candidate_science_budget;
    const auto ranges=ReadChainRangePolicy(view,parent,history,budget.schedule.archive,budget.policy);
    if (!ranges.policy) return false;
    GoldPlanCache plans;
    if (const auto ready=carrier ? ReadyReceipts().Find(current.commitment,{budget.maximum_script_bytes,1,budget.signature}) : nullptr) {
        for (const auto& item : *ready) {
            if (!JudgePrivateGoldReceipt(item.receipt,&item.proof,parent,manager,view,history,*ranges.policy,plans)) return false;
        }
        last=current;
        return true;
    }
    const auto accepted=ReadPrivateGoldBatchWire(payload,manager,[&](auto wire) {
        return ReadPrivateGoldFixtureWitness(wire,parent,manager,view,history,*ranges.policy,plans);
    });
    if (!accepted) return false;
    last=current;
    return true;
}

}
