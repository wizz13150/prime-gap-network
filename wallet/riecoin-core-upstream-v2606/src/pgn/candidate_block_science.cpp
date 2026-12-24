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
#include <pgn/native_autonomous_admission.h>
#include <pgn/native_gold_rosette_claims.h>
#include <pgn/due_payments.h>
#include <pgn/native_gold_lease_authorities.h>
#include <pgn/native_gold_lease_epoch.h>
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
constexpr std::string_view GoldMembershipDomain{"PGN/SCIENCE-BLOCK/2"};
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
    const auto limits=Limits(budget);detail::Writer out{{},limits};
    out.domain(proof.gold_membership?GoldMembershipDomain:Domain);
    out.raw({proof.request.begin(),32});out.raw(proof.report_root);Put(out,proof.signature);
    if(const auto& membership=proof.gold_membership){
        detail::encodingRequire(membership->index<membership->count&&membership->siblings.size()<=64&&
            proof.evidence.segment_bytes.empty()&&proof.evidence.inclusion.index==0&&
            proof.evidence.inclusion.siblings.empty()&&proof.evidence.record_index==0,"Invalid Gold membership proof fields");
        out.raw(membership->legacy_root);
        out.little(membership->count,8);out.little(membership->index,8);out.count(membership->siblings.size());
        for(const auto& sibling:membership->siblings)out.raw(sibling);
    }else{
        Put(out,proof.evidence.segment_bytes);
        out.little(proof.evidence.inclusion.index,4);out.count(proof.evidence.inclusion.siblings.size());
        for(const auto& sibling:proof.evidence.inclusion.siblings)out.raw(sibling);
        out.little(proof.evidence.record_index,8);
    }
    Put(out,proof.evidence.scientific_bytes);return std::move(out.data);
}
CandidateBlockScienceProof Decode(const Bytes& bytes,const ChainSciencePolicy& policy,const NativeBlockScienceBudget& budget){
    const auto limits=Limits(budget);detail::Reader in{bytes,limits};CandidateBlockScienceProof result{};
    const bool membership=bytes.size()>GoldMembershipDomain.size()&&
        std::equal(GoldMembershipDomain.begin(),GoldMembershipDomain.end(),bytes.begin());
    in.domain(membership?GoldMembershipDomain:Domain);
    const auto request=in.digest();std::copy(request.begin(),request.end(),result.request.begin());result.report_root=in.digest();
    result.signature=Get(in,budget.signature.signature_bytes);
    if(membership){
        auto& gold=result.gold_membership.emplace();
        gold.legacy_root=in.digest();gold.count=in.little(8);gold.index=in.little(8);
        const auto siblings=in.count();
        detail::encodingRequire(siblings<=64&&siblings<=(in.data.size()-in.position)/32,"Oversized/truncated Gold branch");
        for(uint64_t i=0;i<siblings;++i)gold.siblings.push_back(in.digest());
    }else{
        result.evidence.segment_bytes=Get(in,policy.Definition().evidence.encoding.max_encoded_bytes);
        result.evidence.inclusion.index=in.little(4);const auto siblings=in.count();
        detail::encodingRequire(siblings<=32&&siblings<=(in.data.size()-in.position)/32,"Oversized/truncated Merkle branch");
        result.evidence.inclusion.siblings.reserve(siblings);
        for(uint64_t i=0;i<siblings;++i)result.evidence.inclusion.siblings.push_back(in.digest());
        result.evidence.record_index=in.little(8);
    }
    result.evidence.scientific_bytes=Get(in,policy.Definition().proof.max_encoded_bytes);
    detail::encodingRequire(in.position==bytes.size()&&Encode(result,budget)==bytes,"Trailing/noncanonical block proof");return result;
}
}
std::optional<CScript> BuildCandidateBlockScienceEnvelope(const CandidateBlockScienceProof& proof,const NativeBlockScienceBudget& budget){
    try{const auto bytes=Encode(proof,budget);CScript script=CScript{}<<OP_RETURN<<Bytes{BlockScienceEnvelopeTag.begin(),BlockScienceEnvelopeTag.end()}<<bytes;
        if(script.size()>budget.maximum_script_bytes)return {};
        return script;
    }catch(const std::invalid_argument&){return {};}
}

bool NativeGoldFollowupsActive(const uint256& chain,const CBlockIndex& parent,const NativeBlockScienceBudget& budget)
{
    const auto& deployment=budget.gold_followups;
    if(!NativeArchiveFreeGold(chain))return false;
    if(deployment)return deployment->chain==chain&&deployment->first_height>0&&
        parent.nHeight>=deployment->first_height-1;
    if(compact_gold_audit::IsGoldTestnetDecember5Genesis(chain))return parent.nHeight>=0;
    static const auto scheduled_chain=*uint256::FromHex("2a3185e952adac47d6b3859f89ebf5972bfa12ff62a5944f1d61659e2ae1d62b");
    constexpr int64_t activation_median_time=1796241600;
    if(chain==scheduled_chain)return parent.GetMedianTimePast()>=activation_median_time;
    // Gold Testnet 093328ec (11 Dec 2026, pillar "one Gold, one block, one payment"): the second and later Golds of
    // a ticket were never paid because no follow-up rule was listed for this genesis. Active at once (Alex): the
    // rule only admits more (follow-up claims, combined rosette roots), so every block already on this chain stays
    // valid; init.cpp lifts the marks an older Core put on follow-up blocks. A reset must list its own genesis here.
    static const auto report_audit_chain=*uint256::FromHex("093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5");
    // Gold Testnet 61589578 (11 Dec 2026 reset): follow-ups from its genesis.
    static const auto weekly_hourly_chain=*uint256::FromHex("61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c");
    // Gold Testnet 1b003fb5 (2026-12-16 reset): follow-ups from its genesis.
    static const auto autonomous_chain=*uint256::FromHex("1b003fb550073a25d2f0ad9d7d4c372097be09f91073b7486c51d917d7b2c4f3");
    // Gold Testnet 551f12d3 (2026-12-17 reset from Beta 116): follow-ups from its genesis.
    static const auto colour_chain=*uint256::FromHex("551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd");
    return chain==report_audit_chain||chain==weekly_hourly_chain||chain==autonomous_chain||chain==colour_chain;
}

std::optional<NativeCandidateReservation> ReadAuditedGoldFollowup(const CCoinsView& view,
    const CBlockIndex& parent,const NativeRequestHistoryArchive& history,const ChainRangePolicy& ranges,
    const NativeBlockScienceBudget& budget,const NativeAuditLedger& ledger,const uint256& request,const Digest& report_root)
{
    using namespace compact_gold_audit;
    if(!NativeGoldFollowupsActive(ranges.Chain(),parent,budget))return {};
    const auto* manager=history.BlockSource();
    const auto fact=view.GetPgnFact(EarlyGoldAuditRequestKey(ranges.Chain(),request));
    if (!manager || !fact) return {};
    const auto* carrier=BranchIndex(parent,manager->m_blockman.LookupBlockIndex(fact->block));
    if (!carrier) return {};

    NativeAuditLedger projected;
    projected.audit_chain=ledger.audit_chain;
    projected.audit_operator_rules=ledger.audit_operator_rules;
    projected.participants=ledger.participants;
    projected.public_admission=ledger.public_admission;
    if (!AppendAcceptedEarlyGoldAudits(*manager,view,history,parent,carrier->nHeight,carrier->nHeight,projected)) return {};
    const auto row=projected.find(request);
    if (row==projected.end() || row->second.report.block!=fact->block ||
        row->second.report.commitment.root!=fact->work) return {};
    return DeriveNativeAuditedGoldFollowupReservation(view,parent,ranges,history,budget.schedule.archive,
        budget.signature,projected,request,report_root).reservation;
}
std::optional<ChainSciencePolicy> ReadTicketSciencePolicy(const CCoinsView& view,const CBlockIndex& parent,
    const NativeRequestHistoryArchive& history,const NativeBlockScienceBudget& budget,
    const NativeCandidateReservation& reservation,const ChainSciencePolicy& science)
{
    const auto started=reservation.TicketStart();
    if (!started || *started==parent.nHeight) return science;
    const auto* block=parent.GetAncestor(*started);
    if (!block) return {};
    const auto start=ReadChainSciencePolicy(view,*block,history,budget.schedule.archive,budget.policy,&budget.schedule,
        &budget.signature,ReplayCacheStorage::MemoryOnly,&parent).policy;
    return start ? std::optional{science.WithTargetOf(*start)} : std::nullopt;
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
    return VerifyNativeCandidateBlockScience(view,parent,history,block,budget,nullptr);
}

NativeBlockScienceCheck VerifyNativeCandidateBlockScience(const CCoinsView& view,const CBlockIndex& parent,
    const NativeRequestHistoryArchive& history,const CBlock& block,const NativeBlockScienceBudget& budget,
    NativeGoldRosetteWork* rosette_work){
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
    const auto due=NativeArchiveFreeGold(ranges.policy->Chain())?ReadDuePayments(view,parent,history,budget,*ranges.policy):DuePayments{};
    if(!due)return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
    // While the chain owes a Gold, one block only may follow: the one that pays it. VerifyNativeScienceCoinbase imposes
    // the rest of its body, once its pay is known.
    if(due->gold&&(*payload!=DuePaymentPayload(*due->gold)||block.vtx.size()!=1||block.nVersion!=4||
       block.GetBlockTime()!=DuePaymentTime(parent)))return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
    std::optional<CandidateBlockScienceProof> proof;
    if(!due->gold)try{proof=Decode(*payload,*policy.policy,budget);}catch(const std::invalid_argument&){return {NativeBlockScienceVerdict::InvalidEncoding,{},{}};}
    using namespace compact_gold_audit;
    const auto& chain=ranges.policy->Chain();
    const bool archive_free=NativeArchiveFreeGold(chain);
    const bool followups=NativeGoldFollowupsActive(chain,parent,budget);
    const auto& coinbase=*block.vtx.front();
    const auto leases=archive_free ? ReadGoldLeasePolicyAt(view,parent,parent,history,*ranges.policy,
        budget.schedule.archive,budget.signature) : GoldLeasePolicyState{true,{}};
    if (!leases.available) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
    auto gold_lease_carrier_height = leases.Policy() && leases.Policy()->epoch.end_range_68
        ? leases.carrier_height : std::nullopt;
    std::optional<uint256> gold_lease_identity;
    const bool installs_first_handover = UsesGoldTestnet(chain) && HasGoldLeaseHandover(coinbase);
    const bool installs_successor = UsesGoldTestnet(chain) && HasGoldLeaseSuccessor(coinbase);
    const bool installs_handover = installs_first_handover || installs_successor;
    if (installs_handover) {
        if ((installs_first_handover && installs_successor) ||
            (installs_first_handover && leases.Policy()) || (installs_successor && !leases.handover))
            return {NativeBlockScienceVerdict::InvalidBlock,{},{}};
        GoldPlanCache plans;
        const auto* current=ReadGoldPlanAt(view,parent,parent,history,budget.schedule.archive,
            *ranges.policy,budget.signature,plans);
        if (!current) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
        const auto authorities=ReadGoldLeaseAuthorities(view,parent,history,budget.policy,budget.schedule,budget.signature);
        if (!authorities) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
        constexpr auto max_bytes = MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR;
        std::optional<GoldLeaseHandover> handover;
        if (installs_successor) {
            handover=DeriveGoldLeaseSuccessor(*leases.handover,parent.GetBlockHash(),*current,
                *authorities,max_bytes,budget.signature);
            const auto descriptor=ReadGoldLeaseSuccessorDescriptor(coinbase,max_bytes);
            if (!handover || descriptor != handover->descriptor)
                return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
        } else {
            handover=ReadGoldLeaseHandover(coinbase,parent.GetBlockHash(),*current,max_bytes,budget.signature);
            if (!handover) return {NativeBlockScienceVerdict::InvalidEncoding,{},{}};
            if (std::ranges::any_of(handover->policy.epoch.issuers,[&](const auto& issuer) {
                return std::ranges::find(*authorities,issuer)==authorities->end();
            })) return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
        }
        if (handover->policy.epoch.end_range_68) {
            if (parent.nHeight == std::numeric_limits<int32_t>::max())
                return {NativeBlockScienceVerdict::InvalidBlock,{},{}};
            gold_lease_carrier_height = parent.nHeight + 1;
            gold_lease_identity = handover->policy.epoch.identity;
        }
    }
    if(proof&&proof->gold_membership&&!followups)return {NativeBlockScienceVerdict::InvalidEncoding,{},{}};
    std::optional<std::vector<EarlyGoldAuditFact>> receipts;
    if (archive_free) {
        receipts=kzg_preview::ReadEarlyGoldFacts(block,chain,{budget.maximum_script_bytes,1,budget.signature});
        if (!receipts || !CheckEarlyGoldAuditFacts(view,chain,*receipts,
                UniqueTicketsActive(GoldChainRulesFor(chain),parent.nHeight+1)))
            return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
    }
    std::optional<NativeCandidateReservation> reservation;
    std::vector<std::pair<uint256,uint256>> ticket_deposits;
    const bool ordinary_claim = archive_free && HasGoldClaim(coinbase);
    const auto rules = GoldChainRulesFor(chain);
    const bool autonomous = archive_free && parent.nHeight < std::numeric_limits<int32_t>::max() &&
        AutonomousAuditsActive(rules, parent.nHeight + 1);
    const bool payable_gaps = PayableGapsKnown(rules, block.GetBlockTime());
    if (installs_successor && !ordinary_claim) return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
    if (due->gold) {
        reservation=DeriveNativeDueGoldReservation(view,parent,*ranges.policy,due->gold->range,due->gold->owner,
            *due->gold->placed,*due->gold->audited);
    } else if (ordinary_claim) {
        const auto claim=ReadGoldClaim(coinbase,{budget.maximum_payload_bytes,1,budget.signature});
        const auto batch=ReadReportBatchRoot(coinbase);
        if (!claim || !batch || claim->request!=proof->request || claim->proof.scientific_root!=proof->report_root)
            return {NativeBlockScienceVerdict::InvalidEncoding,{},{}};
        // Judged from the claim and the height alone, so a refusal says the block is bad, never that this node lacks
        // history: a node that built such blocks with an older Core marks them (ConnectTip) and follows the network again.
        const auto rule_refuses = [&](const GoldClaim& ticket) {
            return !TicketRangeOpen(rules, ticket.range, parent.nHeight + 1) || (rules.SelfReservation() && ticket.lease &&
                !FourCardsAllow(rules, ticket.lease->deadline, ticket.lease->generation[0]));
        };
        if (rule_refuses(*claim)) return {NativeBlockScienceVerdict::RuleRefused,{},{}};
        if (autonomous) {
            // All reports must be eligible on this branch at inclusion, including
            // tickets without Gold. Share the verified lane plans across the batch.
            GoldPlanCache plans;
            bool refused_by_rule{false};
            const auto admitted = [&](const AutonomousDeposit& deposit) {
                const auto& report = deposit.report;
                if (rule_refuses(report)) {
                    refused_by_rule = true;
                    return false;
                }
                if (!AutonomousReportAssigned(view, parent, history, rules, *ranges.policy, budget, plans, report) ||
                    !PayableGapsAdmitted(rules, ranges.policy->Definition(), deposit))
                    return false;
                if (report.request != claim->request) {
                    const auto key = AutonomousTicketDepositKey(chain, report);
                    const auto subject = TicketAuditSubject(report.request, report.owner);
                    if (AutonomousTicketIncluded(view, chain, report) ||
                        std::ranges::any_of(*receipts, [&](const auto& receipt) {
                            return receipt.batch_member && receipt.leaf == subject;
                        })) return false;
                    ticket_deposits.emplace_back(key, AutonomousDepositBinding(report));
                }
                return true;
            };
            const WireBudget wire{budget.maximum_payload_bytes, budget.maximum_coinbase_outputs, budget.signature};
            if (!VerifyAutonomousDeposits(coinbase, chain, *claim, *batch, wire, payable_gaps, admitted))
                return {refused_by_rule ? NativeBlockScienceVerdict::RuleRefused :
                                          NativeBlockScienceVerdict::ScienceRejected,{},{}};
        }
        if (installs_successor && (!claim->lease || !claim->lease->epoch ||
            claim->lease->epoch->identity != leases.Policy()->epoch.identity))
            return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
        const auto identity = ReportIdentity({ToHash(chain),ToHash(claim->request)},
            claim->proof.count_root,claim->proof.scientific_root);
        const auto epoch = claim->lease ? claim->lease->epoch : std::nullopt;
        const auto binding = claim->lease ? GoldClaimLeaseBinding(*claim->lease) : uint256{};
        if (std::ranges::any_of(*receipts,[&](const auto& receipt) {
            return !receipt.batch_member && receipt.request==claim->request && !receipt.MatchesClaim(
                epoch,binding,claim->owner,claim->request,claim->range,uint256{identity});
        })) return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
        if (!detached_audits)
            detached_audits=ReadNativeAuditLedger(view,parent,history,budget.policy,budget.schedule,budget.signature);
        if (!detached_audits || detached_audits->contains(proof->request))
            return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
        reservation=DeriveNativeCompactGoldReservation(view,parent,*ranges.policy,history,budget.schedule.archive,
            budget.signature,*claim,*batch).reservation;
    } else {
        // A follow-up reuses the already included report. It opens no new batch.
        if (autonomous && (HasReportBatchRoot(coinbase) || std::ranges::any_of(coinbase.vout,
                [&](const auto& output) { return IsAutonomousDeposit(output.scriptPubKey, payable_gaps); })))
            return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
        if (!detached_audits)
            detached_audits=ReadNativeAuditLedger(view,parent,history,budget.policy,budget.schedule,budget.signature);
        if (!detached_audits) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
        if (followups)
            reservation=ReadAuditedGoldFollowup(view,parent,history,*ranges.policy,budget,*detached_audits,
                proof->request,proof->report_root);
        if (!reservation) {
            const auto audited=detached_audits->find(proof->request);
            if (audited==detached_audits->end() || !NativeAuditReportQualified(*detached_audits,audited->second) ||
                audited->second.details_root!=std::optional{proof->report_root})
                return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
            reservation=(audited->second.planned_lane ?
                DeriveNativePlannedReservation(view,parent,*ranges.policy,*detached_audits,proof->request,proof->report_root) :
                DeriveNativeCandidateReservation(view,parent,*ranges.policy,history,budget.schedule,proof->request)).reservation;
        }
    }
    if (!reservation) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
    std::vector<VerifiedGoldRosetteClaim> rosette_claims;
    std::vector<GoldRosetteClaim> rosette_payout;
    const bool one_payment=OnePaymentPerGap(GoldChainRulesFor(chain),parent.GetMedianTimePast());
    if (archive_free) {
        const GoldRosetteClaimBudget rosette_budget{budget.maximum_payload_bytes,budget.maximum_coinbase_outputs,
            budget.maximum_payload_bytes,budget.maximum_payload_bytes,followups};
        const auto encoded=ReadGoldRosetteOutputs(coinbase,rosette_budget);
        if (!encoded) return {NativeBlockScienceVerdict::InvalidEncoding,{},{}};
        const auto cohort=GoldRosetteCohortKey({chain,parent.GetBlockHash()});
        if (!encoded->empty() || view.GetPgnFact(cohort)) {
            auto parent_ledger=ReadNativeAuditLedger(view,parent,history,budget.policy,budget.schedule,budget.signature);
            if (!parent_ledger) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
            // Each group of claims is judged on the audits its own block could know: this block's on those of its parent,
            // the parent's own, read again to be paid, on those of the block before it.
            auto prior_ledger=*parent_ledger;
            if (!AppendRosetteAuditSources(view,parent,parent,history,*encoded,ranges.policy->Definition(),*parent_ledger))
                return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
            if (view.GetPgnFact(cohort)) {
                const auto prior=history.Load(view,parent,parent.nHeight,budget.schedule.archive);
                if (!prior.block || !prior.block->Coinbase())
                    return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
                const auto previous=ReadGoldRosetteOutputs(*prior.block->Coinbase(),rosette_budget);
                if (!previous || !parent.pprev ||
                    !AppendRosetteAuditSources(view,parent,*parent.pprev,history,*previous,ranges.policy->Definition(),prior_ledger))
                    return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
            }
            const auto science_at=[&](const CBlockIndex& earlier) {
                return ReadChainSciencePolicy(view,earlier,history,budget.schedule.archive,budget.policy,&budget.schedule,
                    &budget.signature,ReplayCacheStorage::MemoryOnly,&parent).policy;
            };
            auto own=VerifyNativeGoldRosetteClaims(coinbase,parent,*parent_ledger,rosette_budget,science_at,rosette_work);
            if (!own || std::ranges::any_of(*own,[&](const auto& item) {
                    return view.GetPgnFact(GoldRosetteFactKey(chain,item.claim.gap_id)).has_value() ||
                        (one_payment && view.GetPgnFact(item.claim.gap_id));
                })) return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
            auto prior=ReadNativeGoldRosetteSettlement(view,parent,history,budget.schedule.archive,prior_ledger,
                                                      rosette_budget,science_at,rosette_work);
            if (!prior) return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
            rosette_claims=std::move(*own);
            rosette_payout=std::move(*prior);
        }
    }
    if (std::ranges::any_of(rosette_claims,[&](const auto& item) {
            return (due->gold && item.claim.gap_id==due->gold->gap_id) || std::ranges::any_of(due->rosettes,
                [&](const auto& row) { return row.owed.claim.gap_id==item.claim.gap_id; });
        })) return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
    std::vector<VerifiedGoldRosetteClaim> due_rosettes;
    for (const auto& row : due->rosettes) {
        rosette_payout.push_back(row.owed.claim);
        due_rosettes.push_back(row.owed);
    }
    std::optional<int32_t> next_ticket_plan;
    if (archive_free) {
        const auto range=GoldPhysicalRange(ranges.policy->Definition(),reservation->Start());
        if (!range)
            return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
        const auto prior=view.GetPgnFact(GoldPhysicalClaimKey(chain,*range));
        const auto* opening=reservation->AuditedGoldOpening();
        if (opening ? (!prior || *prior!=*opening) : !due->gold && prior.has_value())
            return {NativeBlockScienceVerdict::ScienceRejected,{},{}};
        next_ticket_plan=NextGoldPlanHeight(view,parent,coinbase,history,budget.schedule.archive,
            *ranges.policy,budget.signature);
        if (!next_ticket_plan || (installs_handover && *next_ticket_plan==parent.nHeight+1))
            return {NativeBlockScienceVerdict::InvalidBlock,{},{}};
    }
    std::optional<VerifiedNativeProfiledScience> science;
    std::optional<ReservedScienceVerdict> science_verdict;
    std::optional<std::pair<Integer,Integer>> verified_gap;
    if (due->gold) {
        // Its primes were checked when the report entered its block (PayableGapsAdmitted), its merit just now.
        science=RecordedDueGold(parent.GetBlockHash(),*policy.policy,*reservation,
            (HashWriter{TaggedHash("PGN/GOLD/DUE-WORK/1")} << chain << due->gold->request << due->gold->gap_id).GetHash(),due->gold->gap_id);
        science_verdict=ReservedScienceVerdict::VerifiedCandidate;
        verified_gap.emplace(due->gold->lower,due->gold->gap);
    } else {
    const auto judged=ReadTicketSciencePolicy(view,parent,history,budget,*reservation,*policy.policy);
    if(!judged)return {NativeBlockScienceVerdict::NativeHistoryHeld,{},{}};
    auto checked=VerifyNativeProfiledScience(view,parent,*ranges.policy,*judged,*reservation,
        proof->report_root,proof->signature,proof->evidence,budget.signature,
        proof->gold_membership?&*proof->gold_membership:nullptr);
    if(!checked.candidate)return {NativeBlockScienceVerdict::ScienceRejected,{},checked.verdict};
    if (const auto& gap=checked.candidate->Science().Science().Key(); one_payment &&
        (view.GetPgnFact(GoldRosetteFactKey(chain,gap)) ||
         std::ranges::any_of(rosette_claims,[&](const auto& item) { return item.claim.gap_id==gap; })))
        return {NativeBlockScienceVerdict::ScienceRejected,{},checked.verdict};
    if (archive_free) {
        const auto& definition=policy.policy->Definition();
        const auto gap=decodeCertifiedGap(proof->evidence.scientific_bytes,{definition.proof,definition.evidence.scientific});
        verified_gap.emplace(gap.lower,gap.gap);
    }
    if (std::ranges::any_of(due_rosettes,[&](const auto& owed) { return owed.claim.gap_id==checked.candidate->Science().Science().Key(); }))
        return {NativeBlockScienceVerdict::ScienceRejected,{},checked.verdict};
    science=std::move(checked.candidate);
    science_verdict=checked.verdict;
    }
    HashWriter source{TaggedHash("PGN/UNAPPROVED/CANONICAL-SCIENCE-SOURCE/1")};
    source<<policy.policy->Id()<<science->Science().Science().Key();
    return {NativeBlockScienceVerdict::VerifiedCandidate,VerifiedNativeBlockScience{block.GetHash(),parent.GetBlockHash(),source.GetHash(),
        block.vtx.size(),*ranges.policy,*policy.policy,*science,next_ticket_plan,installs_first_handover,
        gold_lease_carrier_height,gold_lease_identity,std::move(ticket_deposits),
        std::move(rosette_claims),std::move(rosette_payout),
        std::move(verified_gap),std::move(due_rosettes),due->gold ? std::optional{parent.nHeight+1} : std::nullopt},science_verdict};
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
        for (const auto& [deposit, binding] : candidate.m_ticket_deposits) {
            if (view.GetPgnFact(deposit)) throw std::logic_error("Duplicate ticket deposit");
            forward.forward.changes.push_back({deposit, {}, FactClaim{binding, proposed.GetBlockHash()}});
        }
        const auto plan_key=compact_gold_audit::GoldPlanFactKey(chain,proposed.GetBlockHash());
        if (!candidate.m_next_ticket_plan || view.GetPgnFact(plan_key))
            throw std::logic_error("Gold ticket plan state is invalid");
        forward.forward.changes.push_back({plan_key,{},FactClaim{
            compact_gold_audit::EncodeGoldPlanState({*candidate.m_next_ticket_plan,candidate.m_gold_lease_carrier_height}),
            proposed.GetBlockHash()}});
        if (candidate.m_gold_lease_handover) {
            const auto handover=compact_gold_audit::GoldLeaseHandoverFactKey(chain);
            if (view.GetPgnFact(handover)) throw std::logic_error("Duplicate Gold lease handover");
            forward.forward.changes.push_back({handover,{},FactClaim{
                compact_gold_audit::EncodeGoldPlanHeight(proposed.nHeight),proposed.GetBlockHash()}});
        }
        if (candidate.m_gold_lease_identity) {
            const auto key = compact_gold_audit::GoldLeaseEpochIdentityFactKey(chain, *candidate.m_gold_lease_identity);
            if (view.GetPgnFact(key)) throw std::logic_error("Duplicate Gold lease epoch identity");
            forward.forward.changes.push_back({key, {}, FactClaim{
                compact_gold_audit::EncodeGoldPlanHeight(proposed.nHeight), proposed.GetBlockHash()}});
        }
        const auto& reservation=candidate.m_science.Science().Reservation();
        const auto range=compact_gold_audit::GoldPhysicalRange(candidate.m_ranges.Definition(),reservation.Start());
        if (!range) throw std::logic_error("Gold physical range is outside the native domain");
        const auto claim=compact_gold_audit::GoldPhysicalClaimKey(chain,*range);
        const auto prior=view.GetPgnFact(claim);
        if (const auto* opening=reservation.AuditedGoldOpening()) {
            if (!prior || *prior!=*opening) throw std::logic_error("Gold opening changed before applying follow-up");
        } else if (candidate.m_due_height) {
            // The range stays as its audited report left it.
            forward.forward.changes.push_back({DuePaymentFactKey(chain,proposed.GetBlockHash()),{},
                FactClaim{candidate.m_science.Science().Science().Key(),proposed.GetBlockHash()}});
        } else {
            if (prior) throw std::logic_error("Gold physical range already used");
            forward.forward.changes.push_back({claim,{},FactClaim{candidate.m_source,proposed.GetBlockHash()}});
        }
        if (const auto rules = GoldChainRulesFor(chain); rules.SelfReservation() && rules.self_reach) {
            // Frontier rule: each Gold block records the ranges its branch has closed and the highest
            // of them, so the next claim is bounded in O(1). Keyed by the block: undo drops the key.
            const auto frontier = compact_gold_audit::GoldSelfFrontierAt(view, chain, parent);
            if (!frontier) throw std::logic_error("Gold self-reservation frontier is unreadable");
            const auto key = compact_gold_audit::GoldSelfClosedCountKey(chain, proposed.GetBlockHash());
            if (view.GetPgnFact(key)) throw std::logic_error("Duplicate Gold self-reservation frontier");
            auto next = *frontier;
            if (!reservation.AuditedGoldOpening() && !candidate.m_due_height) {
                if (next.closed == std::numeric_limits<uint64_t>::max() ||
                    *range == std::numeric_limits<uint64_t>::max())
                    throw std::logic_error("Gold self-reservation frontier overflow");
                ++next.closed;
                if (!next.top || *next.top < *range) next.top = *range;
            }
            forward.forward.changes.push_back({key, {}, FactClaim{
                compact_gold_audit::EncodeGoldSelfFrontier(next), proposed.GetBlockHash()}});
        } else if (rules.SelfReservation()) {
            // C7: each Gold block of an issuer-free chain records the ranges its branch has closed,
            // so the next claim checks its window in O(1). Without the parent's count (a successor
            // plan, or a parent that recorded none) nothing is written and claims walk the window.
            if (const auto closed = compact_gold_audit::GoldSelfClosedCountAt(view, chain, parent)) {
                const auto key = compact_gold_audit::GoldSelfClosedCountKey(chain, proposed.GetBlockHash());
                if (view.GetPgnFact(key)) throw std::logic_error("Duplicate Gold self-window count");
                const uint64_t next = *closed + (reservation.AuditedGoldOpening() || candidate.m_due_height ? 0 : 1);
                if (next < *closed) throw std::logic_error("Gold self-window count overflow");
                forward.forward.changes.push_back({key, {}, FactClaim{
                    compact_gold_audit::EncodeGoldSelfClosedCount(next), proposed.GetBlockHash()}});
            }
        }
        for (const auto& owed : candidate.m_due_rosettes)
            forward.forward.changes.push_back({GoldRosetteFactKey(chain,owed.claim.gap_id),{},FactClaim{owed.request,proposed.GetBlockHash()}});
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
        int32_t m_height;
        std::span<const FactChange> m_changes;
    public:
        BeforeSource(const CCoinsView& current,FactHead before,int32_t height,std::span<const FactChange> changes)
            :CCoinsViewBacked(const_cast<CCoinsView*>(&current)),m_head(before),m_height(height),m_changes(changes){}
        uint256 GetBestBlock()const override{return m_head.tip;}
        std::optional<FactHead> GetPgnFactHead()const override{return m_head;}
        std::optional<FactClaim> GetPgnFact(const uint256& key)const override{
            const auto delta=std::lower_bound(m_changes.begin(),m_changes.end(),key,
                [](const FactChange& item,const uint256& id){return item.fact<id;});
            if (delta!=m_changes.end()&&delta->fact==key) return {};
            const auto fact=base->GetPgnFact(key);
            if (fact && key==compact_gold_audit::GoldLeaseHandoverFactKey(m_head.chain)) {
                const auto encoded=ReadLE32(fact->work.begin());
                if (encoded>uint32_t(m_height)+1) return {};
            }
            return fact;
        }
    } before{view,*retained->before,source.pprev->nHeight,retained->changes};
    auto checked=VerifyNativeCandidateBlockScience(before,*source.pprev,history,block,budget);
    if(!checked.candidate)return checked;
    try{
        auto rebuilt=PrepareNativeBlockScienceForward(before,*source.pprev,source,*checked.candidate);
        const auto receipts=compact_gold_audit::kzg_preview::ReadEarlyGoldFacts(
            block,head->chain,{budget.maximum_script_bytes,1,budget.signature});
        if(!receipts || !compact_gold_audit::AppendEarlyGoldAuditFacts(rebuilt,before,*receipts,
               UniqueTicketsActive(GoldChainRulesFor(head->chain),source.nHeight)) ||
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
