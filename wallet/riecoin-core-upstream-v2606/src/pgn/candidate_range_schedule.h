// MIT. Read-only UNAPPROVED schedule reconstruction, NOT consensus authority.
#pragma once
#include <pgn/chain_range_policy.h>
#include <pgn/candidate_range_plan.h>
#include <pgn/fact_chainstate.h>
#include <pgn/request_registry.h>
#include <pgn/work_lease_clock.h>
#include <pgn/range_commitment.h>
#include <variant>
namespace pgn::core {
struct CandidateRangeLease {
    CandidateRangeAssignment assignment;
    VerifiedTicketRequest owner;
    int32_t issued;int64_t deadline;
    std::optional<uint256> report_root{};
    std::optional<WorkLease> time_lease{};
};
struct RangeScheduleBudget {
    uint32_t maximum_blocks;size_t maximum_requests,maximum_active_leases;
    RequestHistoryArchiveBudget archive;ConfirmedRequestScanBudget scan;RangeDrawBudget draw;
};
enum class RangeScheduleVerdict {ReconstructedCandidate,InvalidParent,MissingHistory,InvalidHistory,
    BudgetExceeded,PoolExhausted};
struct CandidateRangeSchedule {
    uint256 chain,parent,policy;
    int32_t height;
    std::vector<CandidateRangeLease> active;
    uint64_t issued{},expired{},hashes{};
};
struct RangeScheduleCheck {RangeScheduleVerdict verdict;std::optional<CandidateRangeSchedule> schedule;};
struct RangeLeaseCheck {RangeScheduleVerdict verdict;std::optional<CandidateRangeLease> lease;size_t active_count{};};
// cs_main held. NO caller occupancy, selected request list, seed or range.
// Replays EVERY authenticated native block from this chain's genesis and ALL
// unique signed requests. At block h, assignments use the already known source
// at h-1 (never that block's own hash). Tickets precede their proof block:
// Legacy: issued=h, first proof=h+1, last proof=h+lease_blocks. Timed request
// bodies explicitly bind a duration beginning at the issue block's median
// chain time. The two clock domains have separate expiry queues and identities.
// Expire before allocating for the next block. Full-pool/missing history holds
// result, never drops a request. The genesis policy is chain-authenticated but
// UNAPPROVED; expiry, saturation policy and implicit assignment are candidates.
// A confirmed report keeps its slot occupied while audits are pending.
// A report commitment alone never authorizes completed coverage or rewards.
// One sequential visit per block plus request/lease tree work; native Merkle,
// signature, ancestor, integer-bit and ranked-selection costs remain charged.
// No allocation proportional to the numeric slot domain. No node/DB writes.
RangeScheduleCheck ReconstructCandidateRangeSchedule(const CCoinsView&,const CBlockIndex&,
    const ChainRangePolicy&,const NativeRequestHistoryArchive&,RangeScheduleBudget);
// Same complete authenticated replay, but only one indexed lease is copied.
RangeLeaseCheck ReconstructCandidateRangeLease(const CCoinsView&,const CBlockIndex&,
    const ChainRangePolicy&,const NativeRequestHistoryArchive&,RangeScheduleBudget,const uint256& request);
RangeScheduleCheck VisitCandidateRangeSchedule(const CCoinsView&,const CBlockIndex&,
    const ChainRangePolicy&,const NativeRequestHistoryArchive&,RangeScheduleBudget,
    const std::function<void(const CandidateRangeLease&)>&);

struct CandidateReservationCheck;
struct NativeAuditLedger;
struct ScriptWorkBudget;
namespace compact_gold_audit { struct GoldClaim; }
CandidateReservationCheck DeriveNativeCompactGoldReservation(const CCoinsView&,const CBlockIndex&,
    const ChainRangePolicy&,const NativeRequestHistoryArchive&,RequestHistoryArchiveBudget,ScriptWorkBudget,
    const compact_gold_audit::GoldClaim&,const Digest&);
class NativeCandidateReservation {
    enum class CompactGoldSource { None, CommittedReport, StagedClaim, AuditedFollowup };
    struct PlannedRange {
        RangeContract range;
        CScript actor;
        int32_t plan_height, report_height;
        uint256 plan_anchor, report_anchor;
        CompactGoldSource compact_gold{CompactGoldSource::None};
        std::optional<FactClaim> gold_opening;
        std::optional<int32_t> ticket_start; // the block whose next target judges its gaps, else the parent (ticket_start_target.h)
    };
    uint256 m_parent,m_policy,m_ticket;
    std::variant<CandidateRangeLease, PlannedRange> m_lease;
    NativeCandidateReservation(uint256 parent,uint256 policy,uint256 ticket,CandidateRangeLease lease)
        :m_parent(parent),m_policy(policy),m_ticket(ticket),m_lease(std::move(lease)){}
    friend CandidateReservationCheck DeriveNativeCandidateReservation(const CCoinsView&,const CBlockIndex&,
        const ChainRangePolicy&,const NativeRequestHistoryArchive&,RangeScheduleBudget,const uint256&);
    NativeCandidateReservation(uint256 parent,uint256 policy,uint256 ticket,PlannedRange range)
        :m_parent(parent),m_policy(policy),m_ticket(ticket),m_lease(std::move(range)){}
    friend CandidateReservationCheck DeriveNativePlannedReservation(const CCoinsView&,const CBlockIndex&,
        const ChainRangePolicy&,const NativeAuditLedger&,const uint256&,const Digest&);
    friend CandidateReservationCheck DeriveNativeCompactGoldReservation(const CCoinsView&,const CBlockIndex&,
        const ChainRangePolicy&,const NativeRequestHistoryArchive&,RequestHistoryArchiveBudget,ScriptWorkBudget,
        const compact_gold_audit::GoldClaim&,const Digest&);
    friend CandidateReservationCheck DeriveNativeAuditedGoldFollowupReservation(const CCoinsView&,const CBlockIndex&,
        const ChainRangePolicy&,const NativeRequestHistoryArchive&,RequestHistoryArchiveBudget,ScriptWorkBudget,
        const NativeAuditLedger&,const uint256&,const Digest&);
    friend std::optional<NativeCandidateReservation> DeriveNativeDueGoldReservation(const CCoinsView&,const CBlockIndex&,
        const ChainRangePolicy&,const RangeContract&,const CScript&,const CBlockIndex&,const CBlockIndex&);
    friend bool NativeCandidateReservationAtParent(const CCoinsView&,const CBlockIndex&,const ChainRangePolicy&,
        const NativeCandidateReservation&);
public:
    NativeCandidateReservation(const NativeCandidateReservation&)=default;
    NativeCandidateReservation& operator=(const NativeCandidateReservation&)=default;
    const uint256& Parent()const{return m_parent;}
    const uint256& Policy()const{return m_policy;}
    const uint256& Ticket()const{return m_ticket;}
    const FactClaim* AuditedGoldOpening()const {
        const auto* planned=std::get_if<PlannedRange>(&m_lease);
        return planned && planned->gold_opening ? &*planned->gold_opening : nullptr;
    }
    std::optional<int32_t> TicketStart()const {
        const auto* planned=std::get_if<PlannedRange>(&m_lease);
        return planned ? planned->ticket_start : std::nullopt;
    }
    const CandidateRangeLease& Lease()const{return std::get<CandidateRangeLease>(m_lease);}
    const CScript& MinerScript() const
    {
        const auto* planned=std::get_if<PlannedRange>(&m_lease);
        return planned ? planned->actor : Lease().owner.Request().miner;
    }
    const CScript& RewardScript() const
    {
        const auto* planned=std::get_if<PlannedRange>(&m_lease);
        return planned ? planned->actor : Lease().owner.Request().reward;
    }
    const Integer& Start() const
    {
        const auto* planned=std::get_if<PlannedRange>(&m_lease);
        return planned ? planned->range.start : Lease().assignment.start;
    }
    Integer Length() const
    {
        const auto* planned=std::get_if<PlannedRange>(&m_lease);
        return planned ? planned->range.length : Lease().assignment.end-Lease().assignment.start;
    }
};
enum class CandidateReservationVerdict {BoundToNativeHistory,InvalidParent,NotReserved,HistoryHeld};
struct CandidateReservationCheck {
    CandidateReservationVerdict verdict;std::optional<NativeCandidateReservation> reservation;
    std::optional<RangeScheduleVerdict> history;
};
// Derives owner/reward/range/issue/deadline from the WHOLE native candidate
// history internally, never seals caller DTOs. Native chain authenticity does
// NOT approve these candidate rules, solve bootstrap or authorize chain credit.
CandidateReservationCheck DeriveNativeCandidateReservation(const CCoinsView&,const CBlockIndex&,
    const ChainRangePolicy&,const NativeRequestHistoryArchive&,RangeScheduleBudget,const uint256& request);
// The ledger comes from authenticated native replay or the validated candidate's
// detached settlement. Planned payouts pay the actor named by the Gold plan.
CandidateReservationCheck DeriveNativePlannedReservation(const CCoinsView&,const CBlockIndex&,
    const ChainRangePolicy&,const NativeAuditLedger&,const uint256& request,const Digest& root);
// The right of the owner of a report placed in one block and audited in another (due_payments.h).
std::optional<NativeCandidateReservation> DeriveNativeDueGoldReservation(const CCoinsView&,const CBlockIndex& parent,
    const ChainRangePolicy&,const RangeContract&,const CScript& owner,const CBlockIndex& placed,const CBlockIndex& audited);
CandidateReservationCheck DeriveNativeAuditedGoldFollowupReservation(const CCoinsView&,const CBlockIndex&,
    const ChainRangePolicy&,const NativeRequestHistoryArchive&,RequestHistoryArchiveBudget,ScriptWorkBudget,
    const NativeAuditLedger&,const uint256& request,const Digest& root);
bool NativeCandidateReservationAtParent(const CCoinsView&,const CBlockIndex&,const ChainRangePolicy&,
    const NativeCandidateReservation&);
}
