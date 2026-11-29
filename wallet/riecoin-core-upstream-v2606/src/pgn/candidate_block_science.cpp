#include "native_compact_gold_kzg_carrier_preview.h"
#include <pgn/native_early_gold_accepted_history.h>
#include <pgn/candidate_block_science.h>
#include <pgn/native_science_target.h>
#include <pgn/canonical_encoding.h>
#include <pgn/proposed_ticket_requests.h>
#include <pgn/native_report_commitment.h>
#include <pgn/native_report_audit.h>
#include <pgn/native_detached_audit_transcript.h>
#include <pgn/native_planned_audit_witness.h>
#include <pgn/native_compact_gold_claim.h>
#include <pgn/native_gold_rosette_claims.h>
#include <consensus/consensus.h>
#define PGN_PREVIEW_PLANNED_SETTLEMENT 1
#include <pgn/native_work_duty_admission.h>
#include <consensus/merkle.h>
#include <kernel/cs_main.h>
#include <primitives/block.h>
#include <chain.h>
#include <coins.h>
#include <hash.h>
#include <algorithm>
#include <array>
#include <limits>
namespace pgn::core {
#include "native_detached_audit_ingress.inc"

bool CheckNativeArchiveFreeGoldAuditOutput(const CTransaction& coinbase,bool& receipts)
{
    using namespace compact_gold_audit;
    receipts=HasReceiptScript(coinbase);
    if (HasReportBatchRoot(coinbase) && !ReadReportBatchRoot(coinbase)) return false;
    return std::none_of(coinbase.vout.begin(),coinbase.vout.end(),[](const auto& out){
        return IsCompactAuditOpening(out.scriptPubKey) || IsNativeAuditScript(out.scriptPubKey);
    });
}

bool ApplyNativeArchiveFreeGoldAudits(NativeAuditLedger& ledger,const CCoinsView& view,const CBlockIndex& tip,
    const CBlockIndex& parent,const CTransaction& coinbase,const NativeRequestHistoryArchive& history,
    const RangePolicyReadBudget& policy,const RangeScheduleBudget& schedule,ScriptWorkBudget signatures)
{
    constexpr size_t maximum_block_base_bytes = MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR;
    const auto receipts=compact_gold_audit::VerifyReceiptBatch(view,tip,parent,coinbase,history,policy,
         schedule.archive,ledger,{maximum_block_base_bytes,maximum_block_base_bytes/96,signatures});
    if (!receipts) return false;
    for (const auto& [id,verified] : *receipts) {
        auto report=verified.report;
        report.compact_gold_proof=true;
        ledger.emplace(id,std::move(report));
    }
    return true;
}

namespace {
constexpr std::string_view Domain{"PGN/SCIENCE-BLOCK/1"};
EncodingLimits Limits(const NativeBlockScienceBudget& b){return {0,b.maximum_payload_bytes,0,0};}
bool Valid(const NativeBlockScienceBudget& b){return b.maximum_coinbase_outputs&&b.maximum_script_bytes&&b.maximum_payload_bytes&&b.signature.signature_bytes;}
void Put(detail::Writer& out,const Bytes& bytes){out.count(bytes.size());out.raw(bytes);}
Bytes Get(detail::Reader& in,uint64_t maximum){
    const auto size=in.count();detail::encodingRequire(size<=maximum&&size<=in.data.size()-in.position,"Block proof field exceeds input or limit");
    Bytes result(in.data.begin()+in.position,in.data.begin()+in.position+static_cast<size_t>(size));in.position+=size;return result;
}
Bytes Encode(const CandidateBlockScienceProof& proof,const NativeBlockScienceBudget& budget){
    detail::encodingRequire(Valid(budget)&&!proof.request.IsNull()&&!proof.signature.empty()&&
        proof.signature.size()<=budget.signature.signature_bytes&&proof.evidence.inclusion.siblings.size()<=32,"Invalid block proof fields");
    const auto limits=Limits(budget);detail::Writer out{{},limits};out.domain(Domain);
    out.raw({proof.request.begin(),32});out.raw(proof.report_root);Put(out,proof.signature);Put(out,proof.evidence.segment_bytes);
    out.little(proof.evidence.inclusion.index,4);out.count(proof.evidence.inclusion.siblings.size());
    for(const auto& sibling:proof.evidence.inclusion.siblings)out.raw(sibling);
    out.little(proof.evidence.record_index,8);Put(out,proof.evidence.scientific_bytes);return std::move(out.data);
}
CandidateBlockScienceProof Decode(const Bytes& bytes,const ChainSciencePolicy& policy,const NativeBlockScienceBudget& budget){
    const auto limits=Limits(budget);detail::Reader in{bytes,limits};in.domain(Domain);CandidateBlockScienceProof result;
    const auto request=in.digest();std::copy(request.begin(),request.end(),result.request.begin());result.report_root=in.digest();
    result.signature=Get(in,budget.signature.signature_bytes);result.evidence.segment_bytes=Get(in,policy.Definition().evidence.encoding.max_encoded_bytes);
    result.evidence.inclusion.index=in.little(4);const auto siblings=in.count();
    detail::encodingRequire(siblings<=32&&siblings<=(in.data.size()-in.position)/32,"Oversized/truncated Merkle branch");
    result.evidence.inclusion.siblings.reserve(siblings);for(uint64_t i=0;i<siblings;++i)result.evidence.inclusion.siblings.push_back(in.digest());
    result.evidence.record_index=in.little(8);result.evidence.scientific_bytes=Get(in,policy.Definition().proof.max_encoded_bytes);
    detail::encodingRequire(in.position==bytes.size()&&Encode(result,budget)==bytes,"Trailing/noncanonical block proof");return result;
}
}
std::optional<CScript> BuildCandidateBlockScienceEnvelope(const CandidateBlockScienceProof& proof,const NativeBlockScienceBudget& budget){
    try{const auto bytes=Encode(proof,budget);CScript script=CScript{}<<OP_RETURN<<Bytes{BlockScienceEnvelopeTag.begin(),BlockScienceEnvelopeTag.end()}<<bytes;
        if(script.size()>budget.maximum_script_bytes)return {};
        return script;
    }catch(const std::invalid_argument&){return {};}
}
bool HasNativeCandidateBlockScienceEnvelope(const CBlock& block){
    if(block.vtx.empty()||!block.vtx.front())return false;
    for(const auto& output:block.vtx.front()->vout){
        const auto& script=output.scriptPubKey;auto cursor=script.begin();opcodetype operation;Bytes tag;
        if(script.GetOp(cursor,operation)&&operation==OP_RETURN&&script.GetOp(cursor,operation,tag)&&
           tag==Bytes{BlockScienceEnvelopeTag.begin(),BlockScienceEnvelopeTag.end()})return true;
    }
    return false;
}
NativeBlockScienceCheck VerifyNativeCandidateBlockScience(const CCoinsView& view,const CBlockIndex& parent,
    const NativeRequestHistoryArchive& history,const CBlock& block,const NativeBlockScienceBudget& budget){
    AssertLockHeld(cs_main);
    if(!Valid(budget))return {NativeBlockScienceVerdict::BudgetExceeded,{},{}};
    if(!parent.phashBlock||block.hashPrevBlock!=parent.GetBlockHash()||block.vtx.empty()||!block.vtx[0]||!block.vtx[0]->IsCoinBase())
        return {NativeBlockScienceVerdict::InvalidBlock,{},{}};
    auto compact=CompactAuditOpeningStatus::Absent;
    // A Gold candidate may settle the audit for its own range. This ledger
    // is projected from the checked parent and matching detached witness.
    std::optional<NativeAuditLedger> detached_audits;
    if(!VerifyProposedNativeReportCommitments(view,parent,history,block,budget.policy,budget.schedule,budget.signature)||
       !VerifyProposedNativeAuditEvents(view,parent,history,block,budget.policy,budget.schedule,budget.signature,&compact,&detached_audits)){
        if(compact==CompactAuditOpeningStatus::Waiting)return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
        return {NativeBlockScienceVerdict::InvalidBlock,{},{}};
    }
    for(size_t i=1;i<block.vtx.size();++i)if(!block.vtx[i]||block.vtx[i]->IsCoinBase())return {NativeBlockScienceVerdict::InvalidBlock,{},{}};
    bool mutated=false;if(BlockMerkleRoot(block,&mutated)!=block.hashMerkleRoot||mutated)return {NativeBlockScienceVerdict::InvalidBlock,{},{}};
    if(block.vtx[0]->vout.size()>budget.maximum_coinbase_outputs)return {NativeBlockScienceVerdict::BudgetExceeded,{},{}};
    std::optional<Bytes> payload;
    for(const auto& output:block.vtx[0]->vout){
        const auto& script=output.scriptPubKey;if(script.size()>budget.maximum_script_bytes)return {NativeBlockScienceVerdict::BudgetExceeded,{},{}};
        auto cursor=script.begin();opcodetype operation;Bytes tag,bytes;
        if(!script.GetOp(cursor,operation)||operation!=OP_RETURN||!script.GetOp(cursor,operation,tag)||
           tag!=Bytes{BlockScienceEnvelopeTag.begin(),BlockScienceEnvelopeTag.end()})continue;
        if(payload)return {NativeBlockScienceVerdict::DuplicateProof,{},{}};
        if(!script.GetOp(cursor,operation,bytes)||cursor!=script.end()||output.nValue!=0||
           script!=(CScript{}<<OP_RETURN<<tag<<bytes))return {NativeBlockScienceVerdict::InvalidEncoding,{},{}};
        if(bytes.size()>budget.maximum_payload_bytes)return {NativeBlockScienceVerdict::BudgetExceeded,{},{}};
        payload=std::move(bytes);
    }
    if(!payload)return {NativeBlockScienceVerdict::MissingProof,{},{}};
    const auto ranges=ReadChainRangePolicy(view,parent,history,budget.schedule.archive,budget.policy);
    const auto policy=ReadChainSciencePolicy(view,parent,history,budget.schedule.archive,budget.policy,&budget.schedule,&budget.signature);
    if(!ranges.policy||!policy.policy)return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
    if(!policy.policy->EffectiveParent().IsNull()){
        const auto encoded=NativeScientificHeaderTarget(*policy.policy);
        if(!encoded||block.nNonce!=0||block.nBits!=*encoded)
            return {NativeBlockScienceVerdict::InvalidBlock,{},{}};
    }
    // Requests are NEW proposed bytes, not yet a SCRIPT-valid native ancestor.
    // Never manufacture an accepted index merely to reuse the history scanner.
    // The candidate path still pays full registry replay; production incremental
    // native persistence remains unpaid, so this is NOT a hot-path speed claim.
    std::optional<VerifiedRequestRegistry> registry;
    const RequestReplayBudget replay_budget{budget.schedule.maximum_blocks,budget.schedule.maximum_requests,
        budget.schedule.archive,budget.schedule.scan};
    const auto replay=ReplayConfirmedRequestHistoryToParent(view,parent,history,registry,replay_budget);
    if(replay.verdict!=RequestReplayVerdict::AtParent||!registry)
        return {replay.verdict==RequestReplayVerdict::BudgetExceeded?NativeBlockScienceVerdict::BudgetExceeded:
            NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
    const auto proposed=VerifyProposedTicketRequests(view,parent,*registry,block,budget.schedule.scan,budget.schedule.maximum_requests);
    if(!proposed.batch)return {proposed.verdict==ProposedRequestVerdict::BudgetExceeded?NativeBlockScienceVerdict::BudgetExceeded:
        NativeBlockScienceVerdict::InvalidBlock,{},{}};
    if(!VerifyProposedNativeWorkDuties(view,parent,history,*proposed.batch,budget.policy,budget.schedule,budget.signature))
        return {NativeBlockScienceVerdict::InvalidBlock,{},{}};
    std::optional<CandidateBlockScienceProof> proof;
    try{proof=Decode(*payload,*policy.policy,budget);}catch(const std::invalid_argument&){return {NativeBlockScienceVerdict::InvalidEncoding,{},{}};}
    using namespace compact_gold_audit;
    const auto& chain=ranges.policy->Chain();
    const bool archive_free=NativeArchiveFreeGold(chain);
    if (archive_free) {
        const auto receipts=kzg_preview::ReadEarlyGoldFacts(block,chain,{budget.maximum_script_bytes,1,budget.signature});
        if (!receipts || !CheckEarlyGoldAuditFacts(view,chain,*receipts))
            return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
    }
    const auto& coinbase=*block.vtx.front();
    std::optional<NativeCandidateReservation> reservation;
    if (archive_free && HasGoldClaim(coinbase)) {
        const auto claim=ReadGoldClaim(coinbase,{budget.maximum_payload_bytes,1,budget.signature});
        const auto batch=ReadReportBatchRoot(coinbase);
        if (!claim || !batch || claim->request!=proof->request || claim->proof.scientific_root!=proof->report_root)
            return {NativeBlockScienceVerdict::InvalidEncoding,{},{}};
        if (!detached_audits)
            detached_audits=ReadNativeAuditLedger(view,parent,history,budget.policy,budget.schedule,budget.signature);
        if (!detached_audits || detached_audits->contains(proof->request))
            return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
        reservation=DeriveNativeCompactGoldReservation(view,parent,*ranges.policy,history,budget.schedule.archive,
            budget.signature,*claim,*batch).reservation;
    } else {
        if (!detached_audits)
            detached_audits=ReadNativeAuditLedger(view,parent,history,budget.policy,budget.schedule,budget.signature);
        if (!detached_audits) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
        const auto audited=detached_audits->find(proof->request);
        if (audited==detached_audits->end() || !NativeAuditReportQualified(*detached_audits,audited->second) ||
            audited->second.details_root!=std::optional{proof->report_root})
            return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
        reservation=(audited->second.planned_lane ?
            DeriveNativePlannedReservation(view,parent,*ranges.policy,*detached_audits,proof->request,proof->report_root) :
            DeriveNativeCandidateReservation(view,parent,*ranges.policy,history,budget.schedule,proof->request)).reservation;
    }
    if (!reservation) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
    std::vector<VerifiedGoldRosetteClaim> rosette_claims;
    std::vector<GoldRosetteClaim> rosette_payout;
    if (archive_free) {
        const GoldRosetteClaimBudget rosette_budget{budget.maximum_payload_bytes,budget.maximum_coinbase_outputs,
            budget.maximum_payload_bytes,budget.maximum_payload_bytes};
        const auto encoded=ReadGoldRosetteOutputs(coinbase,rosette_budget);
        if (!encoded) return {NativeBlockScienceVerdict::InvalidEncoding,{},{}};
        const auto cohort=GoldRosetteCohortKey({chain,parent.GetBlockHash()});
        if (!encoded->empty() || view.GetPgnFact(cohort)) {
            auto parent_ledger=ReadNativeAuditLedger(view,parent,history,budget.policy,budget.schedule,budget.signature);
            if (!parent_ledger) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
            if (!AppendRosetteAuditSources(view,parent,history,*encoded,*parent_ledger))
                return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
            if (view.GetPgnFact(cohort)) {
                const auto prior=history.Load(view,parent,parent.nHeight,budget.schedule.archive);
                if (!prior.block || !prior.block->Coinbase())
                    return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
                const auto previous=ReadGoldRosetteOutputs(*prior.block->Coinbase(),rosette_budget);
                if (!previous || !AppendRosetteAuditSources(view,parent,history,*previous,*parent_ledger))
                    return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
            }
            const auto science_at=[&](const CBlockIndex& earlier) {
                return ReadChainSciencePolicy(view,earlier,history,budget.schedule.archive,budget.policy,&budget.schedule,
                    &budget.signature,ReplayCacheStorage::MemoryOnly,&parent).policy;
            };
            auto own=VerifyNativeGoldRosetteClaims(coinbase,parent,*parent_ledger,rosette_budget,science_at);
            if (!own || std::ranges::any_of(*own,[&](const auto& item) {
                    return view.GetPgnFact(GoldRosetteFactKey(chain,item.claim.gap_id)).has_value();
                })) return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
            auto prior=ReadNativeGoldRosetteSettlement(view,parent,history,budget.schedule.archive,*parent_ledger,
                                                      rosette_budget,science_at);
            if (!prior) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
            rosette_claims=std::move(*own);
            rosette_payout=std::move(*prior);
        }
    }
    std::optional<int32_t> next_ticket_plan;
    if (archive_free) {
        const auto range=GoldPhysicalRange(ranges.policy->Definition(),reservation->Start());
        if (!range || view.GetPgnFact(GoldPhysicalClaimKey(chain,*range)))
            return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
        next_ticket_plan=NextGoldPlanHeight(view,parent,coinbase,history,budget.schedule.archive,
            *ranges.policy,budget.signature);
        if (!next_ticket_plan) return {NativeBlockScienceVerdict::InvalidBlock,{},{}};
    }
    auto checked=VerifyNativeProfiledScience(view,parent,*ranges.policy,*policy.policy,*reservation,
        proof->report_root,proof->signature,proof->evidence,budget.signature);
    if(!checked.candidate)return {NativeBlockScienceVerdict::ScienceRejected,{},checked.verdict};
    std::optional<std::pair<Integer,Integer>> verified_gap;
    if (archive_free) {
        const auto& science=policy.policy->Definition();
        const auto gap=decodeCertifiedGap(proof->evidence.scientific_bytes,{science.proof,science.evidence.scientific});
        verified_gap.emplace(gap.lower,gap.gap);
    }
    HashWriter source{TaggedHash("PGN/UNAPPROVED/CANONICAL-SCIENCE-SOURCE/1")};
    source<<policy.policy->Id()<<checked.candidate->Science().Science().Key();
    return {NativeBlockScienceVerdict::VerifiedCandidate,VerifiedNativeBlockScience{block.GetHash(),parent.GetBlockHash(),source.GetHash(),
        block.vtx.size(),*ranges.policy,*policy.policy,*checked.candidate,next_ticket_plan,std::move(rosette_claims),std::move(rosette_payout),
        std::move(verified_gap)},checked.verdict};
}
FactHistoryStep PrepareNativeBlockScienceForward(const CCoinsView& view,const CBlockIndex& parent,
    const CBlockIndex& proposed,const VerifiedNativeBlockScience& candidate){
    AssertLockHeld(cs_main);
    if(!parent.phashBlock||!proposed.phashBlock||proposed.GetBlockHash()!=candidate.m_block||
       parent.GetBlockHash()!=candidate.m_parent||proposed.nTx!=candidate.m_transactions)
        throw std::logic_error("Scientific block metadata must match the exact checked block and parent");
    const std::array claims{candidate.m_science};
    auto forward=PrepareNativeProfiledScienceForward(view,parent,proposed,candidate.m_ranges,candidate.m_policy,claims);
    const auto& chain=candidate.m_policy.Chain();
    if (NativeArchiveFreeGold(chain)) {
        const auto key=compact_gold_audit::GoldSeedFactKey(chain,proposed.GetBlockHash());
        if (view.GetPgnFact(key)) throw std::logic_error("Duplicate Gold audit seed fact");
        forward.forward.changes.push_back({key,{},FactClaim{candidate.m_source,proposed.GetBlockHash()}});
        const auto plan_key=compact_gold_audit::GoldPlanFactKey(chain,proposed.GetBlockHash());
        if (!candidate.m_next_ticket_plan || view.GetPgnFact(plan_key))
            throw std::logic_error("Gold ticket plan state is invalid");
        forward.forward.changes.push_back({plan_key,{},FactClaim{
            compact_gold_audit::EncodeGoldPlanHeight(*candidate.m_next_ticket_plan),proposed.GetBlockHash()}});
        const auto& reservation=candidate.m_science.Science().Reservation();
        const auto range=compact_gold_audit::GoldPhysicalRange(candidate.m_ranges.Definition(),reservation.Start());
        if (!range) throw std::logic_error("Gold physical range is outside the native domain");
        const auto claim=compact_gold_audit::GoldPhysicalClaimKey(chain,*range);
        if (view.GetPgnFact(claim)) throw std::logic_error("Gold physical range already used");
        forward.forward.changes.push_back({claim,{},FactClaim{candidate.m_source,proposed.GetBlockHash()}});
        std::sort(forward.forward.changes.begin(),forward.forward.changes.end(),
            [](const auto& left,const auto& right){ return left.fact<right.fact; });
        if (!AppendGoldRosetteFacts(forward,candidate.m_rosette_claims,
                [&](const auto& fact){ return view.GetPgnFact(fact).has_value(); }))
            throw std::logic_error("Invalid Gold rosette fact transition");
        if (!forward.Valid()) throw std::logic_error("Invalid Gold audit seed transition");
    }
    return forward;
}
NativeBlockScienceCheck RestoreNativePublishedBlockScience(const CCoinsView& view,
    const CBlockIndex& tip,const CBlockIndex& source,const NativeRequestHistoryArchive& history,
    const CBlock& block,const NativeBlockScienceBudget& budget){
    AssertLockHeld(cs_main);
    const auto head=view.GetPgnFactHead();
    if(!head||!head->Valid()||!tip.phashBlock||!source.phashBlock||!source.pprev||!source.pprev->phashBlock||
       source.nHeight<=0||source.nHeight>tip.nHeight||tip.GetAncestor(source.nHeight)!=&source||
       !tip.IsValid(BLOCK_VALID_SCRIPTS)||!source.IsValid(BLOCK_VALID_SCRIPTS)||
       head->tip!=tip.GetBlockHash()||view.GetBestBlock()!=head->tip||block.GetHash()!=source.GetBlockHash())
        return {NativeBlockScienceVerdict::InvalidBlock,{},{}};
    const auto retained=view.GetPgnFactForward(source.GetBlockHash());
    if(!retained||!retained->Valid()||retained->before!=std::optional{FactHead{head->chain,source.pprev->GetBlockHash()}}||
       retained->after!=FactHead{head->chain,source.GetBlockHash()}||retained->changes.empty())
        return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
    for (const auto& delta:retained->changes) {
        if (delta.before || !delta.after || delta.after->block!=source.GetBlockHash() ||
            view.GetPgnFact(delta.fact)!=delta.after) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
    }
    class BeforeSource final:public CCoinsViewBacked {
        FactHead m_head;
        std::span<const FactChange> m_changes;
    public:
        BeforeSource(const CCoinsView& current,FactHead before,std::span<const FactChange> changes)
            :CCoinsViewBacked(const_cast<CCoinsView*>(&current)),m_head(before),m_changes(changes){}
        uint256 GetBestBlock()const override{return m_head.tip;}
        std::optional<FactHead> GetPgnFactHead()const override{return m_head;}
        std::optional<FactClaim> GetPgnFact(const uint256& key)const override{
            const auto delta=std::lower_bound(m_changes.begin(),m_changes.end(),key,
                [](const FactChange& item,const uint256& id){return item.fact<id;});
            return delta!=m_changes.end()&&delta->fact==key?std::nullopt:base->GetPgnFact(key);
        }
    } before{view,*retained->before,retained->changes};
    auto checked=VerifyNativeCandidateBlockScience(before,*source.pprev,history,block,budget);
    if(!checked.candidate)return checked;
    try{
        auto rebuilt=PrepareNativeBlockScienceForward(before,*source.pprev,source,*checked.candidate);
        const auto receipts=compact_gold_audit::kzg_preview::ReadEarlyGoldFacts(
            block,head->chain,{budget.maximum_script_bytes,1,budget.signature});
        if(!receipts || !compact_gold_audit::AppendEarlyGoldAuditFacts(rebuilt,before,*receipts) ||
           rebuilt.forward!=*retained)
            return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
    }catch(const std::logic_error&){return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};}
    return checked;
}
TicketSeedCheck DeriveScientificTicketSeed(const CCoinsView& view,const CBlockIndex& parent,
    const ConfirmedTicketRequest& confirmation,uint32_t delay,const VerifiedNativeBlockScience& science){
    AssertLockHeld(cs_main);
    const uint64_t height=uint64_t(confirmation.Height())+delay;
    if(!delay||height>uint64_t(std::numeric_limits<int32_t>::max()))return {TicketSeedVerdict::InvalidDelay,{}};
    if(!TicketRequestConfirmationOnBranch(view,parent,confirmation)||
       !ChainSciencePolicyOnBranch(view,parent,science.m_policy))return {TicketSeedVerdict::InvalidParent,{}};
    if(height>uint64_t(parent.nHeight))return {TicketSeedVerdict::WaitingForLaterBlock,{}};
    const auto* source=parent.GetAncestor(static_cast<int32_t>(height));
    if(!source||!source->phashBlock||!source->pprev||!source->pprev->phashBlock||
       source->GetBlockHash()!=science.m_block||source->pprev->GetBlockHash()!=science.m_parent||
       source->nTx!=science.m_transactions)return {TicketSeedVerdict::InvalidSeedBlock,{}};
    HashWriter hash{TaggedHash("PGN/UNAPPROVED/SCIENTIFIC-TICKET-SEED/1")};
    hash<<science.m_policy.Chain()<<science.m_source<<confirmation.Request().Id();
    ConfirmedTicketSeed result{confirmation,science.m_block,hash.GetHash(),static_cast<int32_t>(height)};
    result.m_scientific=true;
    result.m_material=science.m_source;result.m_policy=science.m_policy.Id();
    result.m_fact=science.m_science.Science().Science().Key();
    result.m_work=science.m_science.Science().Science().OwnerProof().Context().work;
    if(!TicketSeedOnBranch(view,parent,result))return {TicketSeedVerdict::InvalidSeedBlock,{}};
    return {TicketSeedVerdict::DerivedAtParent,std::move(result)};
}
}
