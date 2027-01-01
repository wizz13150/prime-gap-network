// MIT. Read authenticated early audit receipts from accepted Gold blocks.
#pragma once
#include <pgn/native_compact_gold_kzg_carrier_preview.h>
#include <pgn/native_compact_gold_early_projection.h>
#include <consensus/merkle.h>
#include <pgn/gold_rosette_claim_wire.h>
#include <pgn/gold_rosette_report.h>
#include <pgn/ticket_start_target.h>
#include <sync.h>

#include <map>
#include <memory>
#include <utility>

namespace pgn::core {
// The receipts of the accepted blocks read last. A Gold block asks for those of the blocks before it several times: for
// the pay of its audits, for its rosettes, for its deposits, and again when it is connected. The hash of a block fixes
// every byte of its witness, so what was read and authenticated once under that hash stays true on every branch.
class AcceptedGoldReceipts {
public:
    using Receipts = std::shared_ptr<const std::vector<compact_gold_audit::kzg_preview::VerifiedPrivateGoldReceipt>>;
    // About five kilobytes each; a block without receipts counts as one.
    static constexpr std::size_t GENERATION{5000};

    Receipts Find(const uint256& block)
    {
        LOCK(m_mutex);
        if (const auto found = m_recent.find(block); found != m_recent.end()) return found->second;
        const auto found = m_older.find(block);
        if (found == m_older.end()) return {};
        const auto receipts = found->second;
        Insert(block, receipts);
        return receipts;
    }
    void Keep(const uint256& block, const Receipts& receipts)
    {
        LOCK(m_mutex);
        Insert(block, receipts);
    }
    static AcceptedGoldReceipts& Instance()
    {
        static AcceptedGoldReceipts kept;
        return kept;
    }

private:
    void Insert(const uint256& block, const Receipts& receipts) EXCLUSIVE_LOCKS_REQUIRED(m_mutex)
    {
        if (m_count >= GENERATION) {
            m_older = std::exchange(m_recent, {});
            m_count = 0;
        }
        if (m_recent.emplace(block, receipts).second) m_count += std::max<std::size_t>(1, receipts->size());
    }
    Mutex m_mutex;
    std::map<uint256, Receipts> m_recent GUARDED_BY(m_mutex), m_older GUARDED_BY(m_mutex);
    std::size_t m_count GUARDED_BY(m_mutex){0};
};

// Read only accepted Gold blocks. The generic request cache stores the witness-free coinbase, so its projection cannot
// recover these receipts. The caller has checked that the carrier is a valid block of its branch.
inline AcceptedGoldReceipts::Receipts ReadAcceptedEarlyGoldReceipts(const ChainstateManager& manager,
    const CCoinsView& coins, const NativeRequestHistoryArchive& history, const CBlockIndex& tip, const CBlockIndex& carrier)
{
    using namespace compact_gold_audit;
    const auto hash=carrier.GetBlockHash();
    auto& kept=AcceptedGoldReceipts::Instance();
    if (auto receipts=kept.Find(hash)) return receipts;
    const auto keep=[&](std::vector<kzg_preview::VerifiedPrivateGoldReceipt> read) {
        auto receipts=std::make_shared<const std::vector<kzg_preview::VerifiedPrivateGoldReceipt>>(std::move(read));
        kept.Keep(hash,receipts);
        return receipts;
    };
    CBlock block;
    if (!manager.m_blockman.ReadBlock(block,carrier) || block.vtx.empty()) return {};
    const auto& coinbase=*block.vtx.front();
    if (coinbase.vin.empty()) return {};
    const auto& stack=coinbase.vin[0].scriptWitness.stack;
    if (stack.size()!=2 || !kzg_preview::IsCompactEarlyGoldWitness(stack[1])) return keep({});
    // The request archive authenticates the coinbase txid but deliberately
    // strips witnesses. Bind the witness we read from disk to that coinbase
    // before deriving history from the already accepted receipt.
    const auto known=history.Load(coins,tip,carrier.nHeight,manager.m_options.pgn_candidate_science_budget->schedule.archive);
    if (!known.block || !known.block->Coinbase() || known.block->Coinbase()->GetHash()!=coinbase.GetHash()) return {};
    const int index=GetWitnessCommitmentIndex(block);
    if (index<0) return {};
    const auto reserved=GoldAuditWitnessReservation(stack[1]);
    if (!std::ranges::equal(stack[0],reserved)) return {};
    const auto witness_root=BlockWitnessMerkleRoot(block);
    const auto committed=(HashWriter{}<<witness_root<<reserved).GetHash();
    const auto& output=coinbase.vout[index].scriptPubKey;
    if (!std::equal(committed.begin(),committed.end(),output.begin()+6)) return {};
    const auto& limits=*manager.m_options.pgn_candidate_science_budget;
    if (auto ready=kzg_preview::ReadyReceipts().Find(coinbase.GetWitnessHash().ToUint256(),
            {limits.maximum_script_bytes,1,limits.signature})) {
        kept.Keep(hash,ready);
        return ready;
    }
    auto receipts=kzg_preview::ReadPrivateGoldBatchWire(stack[1],manager,[&](auto wire) {
        return kzg_preview::DecodeAcceptedGoldHistoryEntry(wire,manager);
    });
    if (!receipts) return {};
    return keep(std::move(*receipts));
}

inline bool AppendAcceptedEarlyGoldAudits(const ChainstateManager& manager, const CCoinsView& coins,
    const NativeRequestHistoryArchive& history, const CBlockIndex& tip,
    int32_t first, int32_t last, NativeAuditLedger& ledger)
{
 using namespace compact_gold_audit;
 const auto& budget=*manager.m_options.pgn_candidate_science_budget;
 const auto policy=ReadChainRangePolicy(coins,tip,history,budget.schedule.archive,budget.policy);
 if(!policy.policy)return false;
 for(int32_t height=first;height<=last;++height){
  const auto* carrier=tip.GetAncestor(height);
  if(!carrier || !carrier->pprev || !carrier->IsValid(BLOCK_VALID_SCRIPTS))return false;
  const auto receipts=ReadAcceptedEarlyGoldReceipts(manager,coins,history,tip,*carrier);
  if(!receipts)return false;
  for(const auto& receipt:*receipts){
   const auto* challenge=BranchIndex(*carrier,manager.m_blockman.LookupBlockIndex(receipt.receipt.terms.challenge_anchor));
   if (!challenge) return false;
   auto row=ProjectVerifiedEarlyReceipt(receipt.receipt.terms,receipt.proof,*policy.policy,*carrier,*challenge);
   // A report of a batch that is not its block's Gold has its own row, under the key of its audit fact: it
   // never takes the request's row (a Gold's, or a rival's ticket on the same range), and the readers that
   // look a Gold up by its request never meet it. It shares the period's audit pot like any audited report.
   const auto& audited=receipt.receipt.terms.report;
   const bool batch_member=audited.proof.report_index!=0 || !audited.proof.report_path.empty();
   const auto& audit_chain=policy.policy->Chain();
   const auto request=batch_member ? compact_gold_audit::EarlyReportAuditKey(audit_chain,
       compact_gold_audit::TicketAuditSubject(audited.request,audited.owner)) : audited.request;
   // Nothing placed under a carrier that comes before the rule is concerned: its history is read as before.
   if (const auto rules=GoldChainRulesFor(audit_chain);
       row && audited.lease && TicketTargetActive(rules,carrier->pprev->GetMedianTimePast())) {
       const auto fact=coins.GetPgnFact(batch_member ? compact_gold_audit::AutonomousTicketDepositKey(audit_chain,audited) :
                                                       compact_gold_audit::GoldPhysicalClaimKey(audit_chain,audited.range));
       const auto* placed=fact ? BranchIndex(tip,manager.m_blockman.LookupBlockIndex(fact->block)) : nullptr;
       if (!placed || !placed->pprev) return false;
       row->ticket_start=TicketStartOf(rules,*placed->pprev,placed->GetBlockTime(),audited.lease->deadline);
   }
   if(!row || !NativeAuditReportQualified(ledger,*row) || !ledger.emplace(request,std::move(*row)).second)
      return false;
  }
 }
 return true;
}

// The settlement of a ledger-audit-pay chain reads the audits of its period with this reader.
// Every place that prepares or rechecks a Gold block's pay passes it: a place without it would
// recompute another pay and refuse a valid block.
inline auto AcceptedEarlyGoldAuditReader(const ChainstateManager& manager, const CCoinsView& coins,
    const NativeRequestHistoryArchive& history)
{
    return [&manager, &coins, &history](const CBlockIndex& parent, int32_t first, int32_t last,
                                        NativeAuditLedger& ledger) {
        return AppendAcceptedEarlyGoldAudits(manager, coins, history, parent, first, last, ledger);
    };
}

// The audit of a ticket without a Gold is not recorded under its request: the range of the claimed gap finds it, as one
// ticket is settled per range.
inline std::optional<FactClaim> TicketRosetteFact(const CCoinsView& view,const uint256& chain,
    const GoldRosetteClaimProof& claim,const RangePoolDefinition& domain)
{
    const auto& proof=claim.evidence.scientific_bytes;
    try {
        const auto lower=ReadCertifiedGap(proof,{0,proof.size(),32,0}).first;
        const auto origin=TicketGridOrigin(domain); // both parts of the search lie on one grid
        if (domain.width<=0 || lower<origin) return {};
        const auto range=compact_gold_audit::GoldPhysicalRange(domain,lower-(lower-origin)%domain.width);
        if (!range) return {};
        return view.GetPgnFact(compact_gold_audit::EarlyTicketRangeKey(chain,*range));
    } catch (const std::invalid_argument&) {
        return {};
    }
}

// `claimed_on` is the parent of the block that carries the claims: an audit that entered the chain with that very block,
// or later, was unknown when they were judged. They are read again one block later, to be paid. Without this, a block
// with the audit of a Gold and a rosette of the same ticket was valid, then no block could follow it.
inline bool RosetteAuditKnownAt(const CBlockIndex& carrier,const CBlockIndex& claimed_on)
{
    return carrier.nHeight<=claimed_on.nHeight;
}

inline bool AppendRosetteAuditSources(const CCoinsView& view,const CBlockIndex& tip,const CBlockIndex& claimed_on,
    const NativeRequestHistoryArchive& history,const std::vector<GoldRosetteClaimProof>& claims,
    const RangePoolDefinition& domain,NativeAuditLedger& ledger)
{
    const auto* manager=history.BlockSource();
    const bool tickets=TicketRosettesActive(GoldChainRulesFor(ledger.audit_chain),claimed_on.nHeight+1);
    std::map<uint256,uint256> sources; // The root of a report and the block that carries its audit.
    std::erase_if(ledger,[&](const auto& item) { return item.second.report.height>claimed_on.nHeight; });
    const auto known=[&](std::optional<FactClaim> fact) -> std::optional<FactClaim> {
        if (!fact || !manager) return fact;
        const auto* carrier=BranchIndex(tip,manager->m_blockman.LookupBlockIndex(fact->block));
        // An unknown carrier stays: it is refused below, as before.
        return !carrier || RosetteAuditKnownAt(*carrier,claimed_on) ? fact : std::nullopt;
    };
    for (const auto& claim : claims) {
        const bool held=ledger.contains(claim.request);
        const auto gold=held ? std::nullopt :
            known(view.GetPgnFact(compact_gold_audit::EarlyGoldAuditRequestKey(ledger.audit_chain,claim.request)));
        const auto ticket=tickets ? known(TicketRosetteFact(view,ledger.audit_chain,claim,domain)) : std::nullopt;
        if (!held && !gold && !ticket) return false;
        if (gold) sources.emplace(gold->work,gold->block);
        if (ticket) sources.emplace(ticket->work,ticket->block);
    }
    for (const auto& [key,audit] : ledger) sources.erase(audit.report.commitment.root);
    if (!sources.empty() && !manager) return false;
    std::set<int32_t> carriers;
    for (const auto& [root,block] : sources) {
        const auto* carrier=BranchIndex(tip,manager->m_blockman.LookupBlockIndex(block));
        if (!carrier) return false;
        carriers.insert(carrier->nHeight);
    }
    for (const int32_t height : carriers) {
        NativeAuditLedger projected;
        projected.audit_chain=ledger.audit_chain;
        projected.audit_operator_rules=ledger.audit_operator_rules;
        projected.participants=ledger.participants;
        if (!AppendAcceptedEarlyGoldAudits(*manager,view,history,tip,height,height,projected)) return false;
        for (auto& [key,audit] : projected) {
            const auto wanted=sources.find(audit.report.commitment.root);
            if (wanted==sources.end() || wanted->second!=audit.report.block) continue;
            sources.erase(wanted);
            ledger.emplace(key,std::move(audit));
        }
    }
    return sources.empty();
}
} // namespace pgn::core
