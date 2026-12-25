#include <pgn/candidate_range_schedule.h>
#include <pgn/native_compact_gold_claim.h>
#include <pgn/candidate_range_reader.h>
#include <pgn/branch_index.h>
#include <pgn/ticket_start_target.h>
#include <pgn/native_report_audit.h>
#include <coins.h>
#include <chain.h>
#include <kernel/cs_main.h>
#include <hash.h>
#include <limits>
#include <map>
namespace pgn::core {
namespace {
CandidateRangeScheduleReader& VerifiedScheduleReader(){
    AssertLockHeld(cs_main);
    static CandidateRangeScheduleReader reader;
    return reader;
}
uint256 ReservationIdentity(const uint256& policy,const CandidateRangeLease& lease){
    HashWriter hash{TaggedHash(lease.time_lease?"PGN/UNAPPROVED/NATIVE-RESERVATION/2":"PGN/UNAPPROVED/NATIVE-RESERVATION/1")};
    hash<<policy<<lease.assignment.request<<lease.assignment.seed<<lease.issued;
    if(lease.time_lease)hash<<lease.time_lease->issued<<lease.time_lease->deadline;
    else hash<<lease.deadline;
    return hash.GetHash();
}
}
RangeScheduleCheck ReconstructCandidateRangeSchedule(const CCoinsView& view,const CBlockIndex& parent,
    const ChainRangePolicy& policy,const NativeRequestHistoryArchive& archive,RangeScheduleBudget budget){
    AssertLockHeld(cs_main);
    auto& reader=VerifiedScheduleReader();
    // Admission and RPC require a complete answer. Pay accepted-parent cold
    // replay once in slices; a continuation is not an invalid reservation.
    for(;;){
        auto result=reader.Read(view,parent,policy,archive,budget);
        if(result.verdict!=RangeScheduleVerdict::BudgetExceeded||!reader.MoreWorkPending())return result;
    }
}
RangeLeaseCheck ReconstructCandidateRangeLease(const CCoinsView& view,const CBlockIndex& parent,
    const ChainRangePolicy& policy,const NativeRequestHistoryArchive& archive,RangeScheduleBudget budget,const uint256& request){
    AssertLockHeld(cs_main);
    auto& reader=VerifiedScheduleReader();
    for(;;){
        auto result=reader.ReadLease(view,parent,policy,archive,budget,request);
        if(result.verdict!=RangeScheduleVerdict::BudgetExceeded||!reader.MoreWorkPending())return result;
    }
}
RangeScheduleCheck VisitCandidateRangeSchedule(const CCoinsView& view,const CBlockIndex& parent,
    const ChainRangePolicy& policy,const NativeRequestHistoryArchive& archive,RangeScheduleBudget budget,
    const std::function<void(const CandidateRangeLease&)>& visitor){
    AssertLockHeld(cs_main);auto& reader=VerifiedScheduleReader();
    for(;;){auto result=reader.Visit(view,parent,policy,archive,budget,visitor);
        if(result.verdict!=RangeScheduleVerdict::BudgetExceeded||!reader.MoreWorkPending())return result;
    }
}
CandidateReservationCheck DeriveNativeCandidateReservation(const CCoinsView& view,const CBlockIndex& parent,
    const ChainRangePolicy& policy,const NativeRequestHistoryArchive& archive,RangeScheduleBudget budget,const uint256& request){
    AssertLockHeld(cs_main);
    if(!ChainRangePolicyOnBranch(view,parent,policy))return {CandidateReservationVerdict::InvalidParent,{},{}};
    auto found=ReconstructCandidateRangeLease(view,parent,policy,archive,budget,request);
    if(found.verdict!=RangeScheduleVerdict::ReconstructedCandidate)
        return {CandidateReservationVerdict::HistoryHeld,{},found.verdict};
    if(!found.lease)return {CandidateReservationVerdict::NotReserved,{},found.verdict};
    const auto identity=ReservationIdentity(policy.Id(),*found.lease);
    return {CandidateReservationVerdict::BoundToNativeHistory,
        NativeCandidateReservation{parent.GetBlockHash(),policy.Id(),identity,std::move(*found.lease)},found.verdict};
}
CandidateReservationCheck DeriveNativePlannedReservation(const CCoinsView& view,const CBlockIndex& parent,
    const ChainRangePolicy& policy,const NativeAuditLedger& ledger,const uint256& request,const Digest& root)
{
    AssertLockHeld(cs_main);
    const auto found=ledger.find(request);
    if(!ChainRangePolicyOnBranch(view,parent,policy)||ledger.audit_chain!=policy.Chain())
        return {CandidateReservationVerdict::InvalidParent,{},{}};
    if(found==ledger.end()||!found->second.planned_lane)
        return {CandidateReservationVerdict::NotReserved,{},{}};
    const auto& row=found->second;
    const auto& report=row.report;
    if(!NativeAuditReportQualified(ledger,row)||row.details_root!=std::optional{root}||
       report.commitment.request!=request||row.owner.empty()||row.owner.IsUnspendable()||
       !std::equal(row.range.ticket_id.begin(),row.range.ticket_id.end(),report.commitment.ticket.begin()))
        return {CandidateReservationVerdict::NotReserved,{},{}};
    const NativeCandidateReservation reservation{parent.GetBlockHash(),policy.Id(),report.commitment.ticket,
        NativeCandidateReservation::PlannedRange{row.range,row.owner,*row.planned_lane,report.height,
                                                  report.commitment.parent,report.block,row.compact_gold_proof?
                                                  NativeCandidateReservation::CompactGoldSource::CommittedReport:
                                                  NativeCandidateReservation::CompactGoldSource::None}};
    if(!NativeCandidateReservationAtParent(view,parent,policy,reservation))
        return {CandidateReservationVerdict::InvalidParent,{},{}};
    return {CandidateReservationVerdict::BoundToNativeHistory,reservation,{}};
}

CandidateReservationCheck DeriveNativeCompactGoldReservation(const CCoinsView& view,const CBlockIndex& parent,
    const ChainRangePolicy& policy,const NativeRequestHistoryArchive& history,RequestHistoryArchiveBudget archive,
    ScriptWorkBudget signatures,const compact_gold_audit::GoldClaim& claim,const Digest& batch)
{
    AssertLockHeld(cs_main);
    using namespace compact_gold_audit;
    if (!NativeArchiveFreeGold(policy.Chain()) || !ChainRangePolicyOnBranch(view,parent,policy))
        return {CandidateReservationVerdict::InvalidParent,{},{}};
    GoldPlanCache plans;
    // An issuer-free chain has no lease epoch to read: its claims name the
    // genesis self-reservation identity and resolve their plan by request.
    const bool self_reservation = GoldChainRulesFor(policy.Chain()).SelfReservation();
    const auto reference = claim.lease && !self_reservation ? claim.lease->epoch : std::nullopt;
    const auto leases = self_reservation ? GoldLeasePolicyState{true, {}} : reference
        ? ReadGoldLeasePolicyByIdentityAt(view, parent, parent, reference->identity, history, policy, archive, signatures)
        : ReadGoldLeasePolicyAt(view, parent, parent, history, policy, archive, signatures);
    const auto* plan = reference
        ? ReadGoldLeaseCarrierPlan(view, parent, parent, leases, history, policy, archive, signatures, plans)
        : ReadGoldPlanForRequest(view,parent,parent,history,archive,policy,signatures,claim.range,claim.request,plans);
    if (!plan || !leases.available || !VerifyGoldClaim(claim,view,parent,*plan,policy,batch,leases.Policy(),signatures))
        return {CandidateReservationVerdict::NotReserved,{},{}};
    const auto& pool=policy.Definition();
    const Integer start=TicketRangeStart(pool,claim.range);
    Integer end=start+pool.width;
    if (pool.limit && end>*pool.limit) end=*pool.limit;
    if (end<=start) return {CandidateReservationVerdict::NotReserved,{},{}};
    const auto ticket=plan->TicketIdentity(claim.range);
    NativeCandidateReservation reservation{parent.GetBlockHash(),policy.Id(),ticket,
        NativeCandidateReservation::PlannedRange{{ToHash(ticket),start,end-start,100},claim.owner,
            plan->AnchorHeight(),parent.nHeight,plan->Anchor(),parent.GetBlockHash(),
            NativeCandidateReservation::CompactGoldSource::StagedClaim,{},
            claim.lease ? TicketStartBlock(GoldChainRulesFor(policy.Chain()),parent,claim.lease->deadline) : std::nullopt}};
    return {CandidateReservationVerdict::BoundToNativeHistory,std::move(reservation),{}};
}

CandidateReservationCheck DeriveNativeAuditedGoldFollowupReservation(const CCoinsView& view,const CBlockIndex& parent,
    const ChainRangePolicy& policy,const NativeRequestHistoryArchive& history,RequestHistoryArchiveBudget archive,
    ScriptWorkBudget signatures,const NativeAuditLedger& ledger,const uint256& request,const Digest& root)
{
    AssertLockHeld(cs_main);
    using namespace compact_gold_audit;
    if (!NativeArchiveFreeGold(policy.Chain()) || !ChainRangePolicyOnBranch(view,parent,policy) ||
        ledger.audit_chain!=policy.Chain()) return {CandidateReservationVerdict::InvalidParent,{},{}};

    const auto found=ledger.find(request);
    if (found==ledger.end()) return {CandidateReservationVerdict::NotReserved,{},{}};
    const auto& row=found->second;
    const auto& report=row.report;
    const auto range=GoldPhysicalRange(policy.Definition(),row.range.start);
    if (!range || !row.compact_gold_proof || !NativeAuditReportQualified(ledger,row) ||
        row.details_root!=std::optional{root} || report.commitment.request!=request ||
        ToHash(report.commitment.ticket)!=row.range.ticket_id) return {CandidateReservationVerdict::NotReserved,{},{}};

    const auto physical=view.GetPgnFact(GoldPhysicalClaimKey(policy.Chain(),*range));
    const auto* source=history.BlockSource();
    if (!physical || !source) return {CandidateReservationVerdict::HistoryHeld,{},{}};
    const auto* opening=BranchIndex(parent,source->m_blockman.LookupBlockIndex(physical->block));
    const auto* challenge=BranchIndex(parent,source->m_blockman.LookupBlockIndex(report.commitment.parent));
    const auto* carrier=parent.GetAncestor(report.height);
    if (!opening || !challenge || !carrier || parent.GetAncestor(opening->nHeight)!=opening ||
        parent.GetAncestor(challenge->nHeight)!=challenge ||
        carrier->GetBlockHash()!=report.block) return {CandidateReservationVerdict::InvalidParent,{},{}};

    const auto record=history.Load(view,parent,opening->nHeight,archive);
    if (!record.block || !record.block->Coinbase()) return {CandidateReservationVerdict::HistoryHeld,{},{}};
    const auto claim=ReadGoldClaim(*record.block->Coinbase(),{archive.coinbase_bytes,1,signatures});
    if (!claim || claim->request!=request || claim->range!=*range || claim->owner!=row.owner ||
        claim->proof.scientific_root!=root) return {CandidateReservationVerdict::NotReserved,{},{}};
    const auto identity=ReportIdentity({ToHash(policy.Chain()),ToHash(request)},claim->proof.count_root,root);
    if (uint256{identity}!=report.commitment.root) return {CandidateReservationVerdict::NotReserved,{},{}};

    NativeCandidateReservation result{parent.GetBlockHash(),policy.Id(),report.commitment.ticket,
        NativeCandidateReservation::PlannedRange{row.range,row.owner,challenge->nHeight,report.height,
            challenge->GetBlockHash(),report.block,NativeCandidateReservation::CompactGoldSource::AuditedFollowup,*physical,
            claim->lease && opening->pprev ? TicketStartBlock(GoldChainRulesFor(policy.Chain()),*opening->pprev,claim->lease->deadline)
                                           : std::nullopt}};
    if (!NativeCandidateReservationAtParent(view,parent,policy,result))
        return {CandidateReservationVerdict::InvalidParent,{},{}};
    return {CandidateReservationVerdict::BoundToNativeHistory,std::move(result),{}};
}

std::optional<NativeCandidateReservation> DeriveNativeDueGoldReservation(const CCoinsView& view,const CBlockIndex& parent,
    const ChainRangePolicy& policy,const RangeContract& range,const CScript& owner,const CBlockIndex& placed,const CBlockIndex& audited)
{
    AssertLockHeld(cs_main);
    if (!placed.pprev || owner.empty() || owner.IsUnspendable()) return {};
    NativeCandidateReservation right{parent.GetBlockHash(),policy.Id(),uint256{range.ticket_id},
        NativeCandidateReservation::PlannedRange{range,owner,placed.nHeight-1,audited.nHeight,placed.pprev->GetBlockHash(),
            audited.GetBlockHash(),NativeCandidateReservation::CompactGoldSource::AuditedFollowup,{},{}}};
    if (!NativeCandidateReservationAtParent(view,parent,policy,right)) return {};
    return right;
}

bool NativeCandidateReservationAtParent(const CCoinsView& view,const CBlockIndex& parent,const ChainRangePolicy& policy,
    const NativeCandidateReservation& reservation){
    AssertLockHeld(cs_main);
    if(!ChainRangePolicyOnBranch(view,parent,policy)||reservation.Parent()!=parent.GetBlockHash()||
       reservation.Policy()!=policy.Id())return false;
    if(const auto* planned=std::get_if<NativeCandidateReservation::PlannedRange>(&reservation.m_lease)){
        if (planned->compact_gold!=NativeCandidateReservation::CompactGoldSource::None) {
            if (!NativeArchiveFreeGold(policy.Chain()) || planned->plan_height<0) return false;
            const auto* anchor=parent.GetAncestor(planned->plan_height);
            if (!anchor || !anchor->phashBlock || !anchor->IsValid(BLOCK_VALID_SCRIPTS) ||
                anchor->GetBlockHash()!=planned->plan_anchor) return false;
            if (planned->compact_gold==NativeCandidateReservation::CompactGoldSource::StagedClaim)
                return planned->report_height==parent.nHeight && planned->report_anchor==parent.GetBlockHash();
            const auto latest_report=planned->compact_gold==NativeCandidateReservation::CompactGoldSource::AuditedFollowup
                ?parent.nHeight:parent.nHeight-1;
            if (planned->plan_height>=planned->report_height || planned->report_height>latest_report) return false;
            const auto* report=parent.GetAncestor(planned->report_height);
            return report && report->phashBlock && report->IsValid(BLOCK_VALID_SCRIPTS) &&
                report->GetBlockHash()==planned->report_anchor;
        }
        if(planned->plan_height==0)
            return planned->report_height==parent.nHeight&&planned->plan_anchor==policy.Chain()&&
                planned->report_anchor==parent.GetBlockHash();
        if(planned->plan_height<1||planned->plan_height>=planned->report_height||
           planned->report_height>=parent.nHeight)return false;
        const auto* plan=parent.GetAncestor(planned->plan_height);
        const auto* report=parent.GetAncestor(planned->report_height);
        return plan&&report&&plan->IsValid(BLOCK_VALID_SCRIPTS)&&report->IsValid(BLOCK_VALID_SCRIPTS)&&
            plan->GetBlockHash()==planned->plan_anchor&&report->GetBlockHash()==planned->report_anchor;
    }
    return reservation.Lease().issued<=parent.nHeight&&(reservation.Lease().report_root||
            (reservation.Lease().time_lease?!reservation.Lease().time_lease->expired(parent.nHeight,parent.GetMedianTimePast()):reservation.Lease().deadline>parent.nHeight));
}
}
