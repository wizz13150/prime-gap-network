#pragma once

#include <pgn/candidate_block_science.h>
#include <pgn/candidate_block_bootstrap.h>
#include <pgn/native_detached_audit_transcript.h>
#include <pgn/native_ticket_lanes.h>

namespace pgn::core::audit_opening_candidate {

struct PlannedAuditWitness {
    int32_t plan_height{}, batch_height{};
    uint256 batch_anchor;
    Bytes plan, reports, openings;

    SERIALIZE_METHODS(PlannedAuditWitness, obj)
    {
        READWRITE(obj.plan_height, obj.batch_height, obj.batch_anchor, obj.plan, obj.reports, obj.openings);
    }
};

// Legacy single-report witnesses use 0 at genesis and -1 afterward.
// A batch prefixes both streams with its record count.
inline constexpr int32_t GENESIS_LANE_AUDIT_BATCH = -2;
inline constexpr uint64_t MAX_GENESIS_LANE_AUDITS_PER_GOLD = 32;

inline std::optional<PlannedAuditWitness> DecodePlannedAuditWitness(std::span<const unsigned char> witness,
    size_t maximum_bytes)
{
    // A zero count cannot represent an ordinary detached settlement.
    if(witness.empty()||witness.front()!=0||witness.size()>maximum_bytes)return {};
    try {
        DataStream stream{std::as_bytes(witness.subspan(1))};
        PlannedAuditWitness decoded;
        stream >> decoded;
        if(stream.empty()&&!decoded.batch_anchor.IsNull()&&!decoded.openings.empty()&&decoded.openings.front()!=0)
            return decoded;
    } catch(const std::ios_base::failure&) {
    }
    return {};
}

inline std::optional<VerifiedNativeRequestBlock> ReadGoldCoinbase(const CCoinsView& view,
    const CBlockIndex& tip, int32_t height, const NativeRequestHistoryArchive& history,
    RequestHistoryArchiveBudget budget)
{
    auto loaded=history.Load(view,tip,height,budget);
    if (loaded.block && IsHorizonC3Testnet(loaded.block->Chain()) &&
        ReadAuditOpeningCoinbaseCommitment(*loaded.block->Coinbase(), TICKET_LANE_PLAN_TAG))
        return std::move(loaded.block);
#ifdef PGN_PRIVATE_WIDE_COORDINATION_FIXTURE
    // Give an isolated real-width Windows miner a test assignment without
    // warming a legacy Gold. This branch only exists in the distinct QA build.
    if(loaded.block&&
       ReadAuditOpeningCoinbaseCommitment(*loaded.block->Coinbase(),TICKET_LANE_PLAN_TAG))
        return std::move(loaded.block);
#endif
    if(!loaded.block||!std::any_of(loaded.block->Coinbase()->vout.begin(),loaded.block->Coinbase()->vout.end(),
        [](const auto& output){return IsAuditWitnessTag(output.scriptPubKey,BlockScienceEnvelopeTag);}))
        return {};
    return std::move(loaded.block);
}

inline bool ApplyGenesisPlannedAuditWitness(NativeAuditLedger& ledger,const CCoinsView& view,
    const CBlockIndex& authenticated_tip,const CBlockIndex& parent,const ChainRangePolicy& policy,
    const NativeRequestHistoryArchive& history,
    const RangeScheduleBudget& schedule,ScriptWorkBudget signature,const PlannedAuditWitness& witness,
    const TicketLanePlan& plan)
{
    const auto& chain=policy.Chain();
    const bool batched=witness.batch_height==GENESIS_LANE_AUDIT_BATCH;
    if(!parent.phashBlock||(!batched&&witness.batch_height!=(parent.nHeight==0?0:-1))||
       witness.batch_anchor!=parent.GetBlockHash()||ledger.audit_chain!=chain) return false;
    const auto genesis=history.Load(view,authenticated_tip,0,schedule.archive).block;
    if(!genesis||!std::any_of(genesis->Coinbase()->vout.begin(),genesis->Coinbase()->vout.end(),
        [](const auto& out){return out.scriptPubKey==NativeGoldOnlyGenesisMarker();})) return false;
    const auto& domain=policy.Definition();
    const auto lanes=VerifiedTicketLanes::VerifyGenesis(parent,*genesis,plan,domain.slots.convert_to<uint64_t>());
    if(!lanes) return false;

    // Validate only the incoming entries. Historical ranges are probed for
    // duplicates and do not need to be copied for each Gold.
    NativeAuditLedger scratch;
    scratch.audit_chain=ledger.audit_chain;
    scratch.audit_operator_rules=ledger.audit_operator_rules;
    scratch.participants=ledger.participants;
    scratch.public_admission=true;
    try {
        DataStream signed_report{std::as_bytes(std::span{witness.reports})};
        DataStream audit{std::as_bytes(std::span{witness.openings})};
        const auto count=ReadCompactSize(audit);
        if(batched) {
            if(count<2||count>MAX_GENESIS_LANE_AUDITS_PER_GOLD||ReadCompactSize(signed_report)!=count)
                return false;
        } else if(count!=1) {
            return false;
        }
        std::optional<uint64_t> previous;
        for(uint64_t i=0;i<count;++i){
            TicketLaneReport report;
            std::array<GenesisAuditNonce,2> quotes;
            DetachedAuditReceipt receipt;
            signed_report>>report;
            for(auto& quote:quotes) signed_report>>quote;
            audit>>receipt;
            if(receipt.signing_height<0||receipt.signing_height>parent.nHeight||
               (previous&&report.range<=*previous)) return false;
            previous=report.range;

            const auto request=lanes->RequestIdentity(report.range);
            if(ledger.contains(request)) return false;
            const auto* signing_parent=parent.GetAncestor(receipt.signing_height);
            if(!signing_parent) return false;
            const auto seed=lanes->VerifyGenesisAuditNonces(parent,report,quotes,signature,signing_parent);
            if(!seed) return false;
            const auto ticket=lanes->TicketIdentity(report.range);
            const Integer start=domain.origin+domain.width*report.range;
            Integer end=start+domain.width;
            if(domain.limit&&end>*domain.limit) end=*domain.limit;
            if(end<=start) return false;
            Digest ticket_bytes;
            std::copy(ticket.begin(),ticket.end(),ticket_bytes.begin());
            NativeReportAudit row{ConfirmedNativeReport{
                NativeReportCommitment{request,ticket,report.report_root,chain,report.signature},
                parent.GetBlockHash(),parent.nHeight},
                report.actor,RangeContract{ticket_bytes,start,end-start,100}};
            row.planned_lane=0;
            scratch.emplace(request,std::move(row));
            // A receipt can only mutate its own new report.
            const auto first=DecodeNativeAuditEnvelope(receipt.transcript.front().scriptPubKey);
            if(!first||first->request!=request||
               !ApplyDetachedAuditTranscript(scratch,parent,*signing_parent,chain,signature,receipt.transcript,
                    receipt.owner_release,&*seed)) return false;
        }
        if(!signed_report.empty()||!audit.empty()) return false;
    } catch(const std::ios_base::failure&) {
        return false;
    }
    ledger.merge(scratch);
    return true;
}

inline bool ApplyPlannedAuditWitness(NativeAuditLedger& ledger, const CCoinsView& view,
    const CBlockIndex& authenticated_tip, const CBlockIndex& parent, const ChainRangePolicy& policy,
    const NativeRequestHistoryArchive& history, const RangeScheduleBudget& schedule, ScriptWorkBudget signature,
    std::span<const unsigned char> witness, size_t maximum_bytes)
{
    if(authenticated_tip.GetAncestor(parent.nHeight)!=&parent||
       policy.Definition().slots>std::numeric_limits<uint64_t>::max())return false;
    const auto decoded=DecodePlannedAuditWitness(witness,maximum_bytes);
    if(!decoded)return false;
    const auto plan=DecodeTicketLanePlan(decoded->plan,maximum_bytes);
    if(!plan)return false;
    if(decoded->plan_height==0)
        return ApplyGenesisPlannedAuditWitness(ledger,view,authenticated_tip,parent,policy,history,
            schedule,signature,*decoded,*plan);
    const auto reports=DecodeTicketReportBatch(decoded->reports,maximum_bytes);
    if(!reports)return false;

    // Both commitments come from authenticated coinbases on the current
    // branch. The signed batch is required to precede the audit seed.
    if(decoded->plan_height<1||decoded->plan_height>=decoded->batch_height||decoded->batch_height>=parent.nHeight)
        return false;
    const auto plan_block=ReadGoldCoinbase(view,authenticated_tip,decoded->plan_height,history,schedule.archive);
    const auto batch_block=history.Load(view,authenticated_tip,decoded->batch_height,schedule.archive).block;
    if(!plan_block||plan_block->Block()!=reports->plan||
       !batch_block||batch_block->Block()!=decoded->batch_anchor)return false;
    const auto lanes=VerifiedTicketLanes::Verify(view,authenticated_tip,*plan_block,*plan,
                                                 policy.Definition().slots.convert_to<uint64_t>());
    if(!lanes)return false;
    const auto confirmed=VerifiedTicketReportBatch::Verify(
        view,authenticated_tip,*batch_block,*lanes,reports->reports,{},signature);
    if(!confirmed)return false;

    const auto outputs=DecodeNativeDetachedAuditOutputs(decoded->openings);
    if(!outputs||outputs->empty())return false;
    const auto projection=confirmed->ProjectAuditReports(ledger,view,authenticated_tip,policy);
    if(!projection)return false;
    std::map<uint256,NativeReportAudit> previous;
    const bool confined=std::all_of(outputs->begin(),outputs->end(),[&](const auto& output){
        const auto event=DecodeNativeAuditEnvelope(output.scriptPubKey);
        if(!event||!projection->reports.contains(event->request))return false;
        if(!projection->inserted.contains(event->request))
            previous.try_emplace(event->request,ledger.at(event->request));
        return true;
    });
    if(confined&&ApplyNativeDetachedAudit(ledger,parent,CTransaction{CMutableTransaction{}},
                                          policy.Chain(),signature,decoded->openings))return true;
    for(const auto& id:projection->inserted)ledger.erase(id);
    for(auto& [id,state]:previous)ledger.at(id)=std::move(state);
    return false;
}

} // namespace pgn::core::audit_opening_candidate
