// MIT. Read authenticated early audit receipts from accepted Gold blocks.
#pragma once
#include <pgn/native_compact_gold_kzg_carrier_preview.h>
#include <pgn/native_compact_gold_early_projection.h>
#include <consensus/merkle.h>
#include <pgn/gold_rosette_claim_wire.h>

namespace pgn::core {
inline bool AppendAcceptedEarlyGoldAudits(const ChainstateManager& manager, const CCoinsView& coins,
    const NativeRequestHistoryArchive& history, const CBlockIndex& tip,
    int32_t first, int32_t last, NativeAuditLedger& ledger)
{
 using namespace compact_gold_audit;
 const auto& budget=*manager.m_options.pgn_candidate_science_budget;
 const auto policy=ReadChainRangePolicy(coins,tip,history,budget.schedule.archive,budget.policy);
 if(!policy.policy)return false;
 // Read only accepted Gold blocks. The generic request cache stores the
 // witness-free coinbase, so its projection cannot recover these receipts.
 for(int32_t height=first;height<=last;++height){
  const auto* carrier=tip.GetAncestor(height);
  CBlock block;
  if(!carrier || !carrier->pprev || !carrier->IsValid(BLOCK_VALID_SCRIPTS) ||
     !manager.m_blockman.ReadBlock(block,*carrier) || block.vtx.empty())return false;
  const auto& coinbase=*block.vtx.front();
  if(coinbase.vin.empty())return false;
  const auto& stack=coinbase.vin[0].scriptWitness.stack;
  if (stack.size()!=2 || !kzg_preview::IsCompactEarlyGoldWitness(stack[1])) continue;
  // The request archive authenticates the coinbase txid but deliberately
  // strips witnesses. Bind the witness we read from disk to that coinbase
  // before deriving history from the already accepted receipt.
  const auto known=history.Load(coins,tip,height,budget.schedule.archive);
  if(!known.block || !known.block->Coinbase() || known.block->Coinbase()->GetHash()!=coinbase.GetHash())
     return false;
  const int index=GetWitnessCommitmentIndex(block);
  if(index<0)return false;
  const auto reserved=GoldAuditWitnessReservation(stack[1]);
  if(!std::ranges::equal(stack[0],reserved))return false;
  const auto witness_root=BlockWitnessMerkleRoot(block);
  const auto committed=(HashWriter{}<<witness_root<<reserved).GetHash();
  const auto& output=coinbase.vout[index].scriptPubKey;
  if(!std::equal(committed.begin(),committed.end(),output.begin()+6))return false;
  const auto receipts=kzg_preview::ReadPrivateGoldBatchWire(stack[1],manager,[&](auto wire){
    return kzg_preview::DecodeAcceptedGoldHistoryEntry(wire,manager);
  });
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
       uint256{compact_gold_audit::ReportOwnedLeaf(compact_gold_audit::ReportIdentity(
           {ToHash(audit_chain),ToHash(audited.request)},audited.proof.count_root,audited.proof.scientific_root),
           audited.owner)}) : audited.request;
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

inline bool AppendRosetteAuditSources(const CCoinsView& view,const CBlockIndex& tip,
    const NativeRequestHistoryArchive& history,const std::vector<GoldRosetteClaimProof>& claims,
    NativeAuditLedger& ledger)
{
    const auto* manager=history.BlockSource();
    std::set<int32_t> carriers;
    std::map<uint256,FactClaim> sources;
    for (const auto& claim : claims) {
        if (ledger.contains(claim.request)) continue;
        const auto fact=view.GetPgnFact(compact_gold_audit::EarlyGoldAuditRequestKey(ledger.audit_chain,claim.request));
        if (!fact || !manager) return false;
        const auto* carrier=BranchIndex(tip,manager->m_blockman.LookupBlockIndex(fact->block));
        if (!carrier) return false;
        carriers.insert(carrier->nHeight);
        sources.emplace(claim.request,*fact);
    }
    for (const int32_t height : carriers) {
        NativeAuditLedger projected;
        projected.audit_chain=ledger.audit_chain;
        projected.audit_operator_rules=ledger.audit_operator_rules;
        projected.participants=ledger.participants;
        if (!AppendAcceptedEarlyGoldAudits(*manager,view,history,tip,height,height,projected)) return false;
        for (const auto& claim : claims) {
            const auto wanted=sources.find(claim.request);
            if (wanted==sources.end()) continue;
            if (auto node=projected.extract(claim.request); !node.empty()) {
                const auto& audit=node.mapped().report;
                if(audit.block!=wanted->second.block || audit.commitment.root!=wanted->second.work) return false;
                ledger.insert(std::move(node));
            }
        }
    }
    return std::ranges::all_of(claims,[&](const auto& claim){return ledger.contains(claim.request);});
}
} // namespace pgn::core
