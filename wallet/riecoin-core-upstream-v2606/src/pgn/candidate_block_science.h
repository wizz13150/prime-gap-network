// MIT. Native full-block proof ingress candidate; NOT activated consensus.
#pragma once
#include <pgn/gold_ticket_target.h>
#include <pgn/candidate_reserved_science.h>
#include <pgn/gold_rosette_fact.h>
class CBlock;
namespace pgn::core {
class NativeGoldRosetteWork;
inline constexpr std::string_view BlockScienceEnvelopeTag{"PGNPROOF-UNAPPROVED-1"};
// Untrusted sender bytes, not a ticket, signature, mathematics or block seal.
struct CandidateBlockScienceProof {
    uint256 request;Digest report_root;Bytes signature;EncodedCommittedGapEvidence evidence;
    std::optional<GoldCandidateMembership> gold_membership{};
};
struct NativeGoldFollowupActivation {
    uint256 chain;
    int32_t first_height;
};
struct NativeBlockScienceBudget {
    RangePolicyReadBudget policy;RangeScheduleBudget schedule;ScriptWorkBudget signature;
    uint32_t maximum_coinbase_outputs;uint64_t maximum_script_bytes,maximum_payload_bytes;
    std::optional<NativeGoldFollowupActivation> gold_followups{};
};
std::optional<CScript> BuildCandidateBlockScienceEnvelope(const CandidateBlockScienceProof&,const NativeBlockScienceBudget&);
bool NativeGoldFollowupsActive(const uint256&,const CBlockIndex&,const NativeBlockScienceBudget&);
std::optional<NativeCandidateReservation> ReadAuditedGoldFollowup(const CCoinsView&,const CBlockIndex&,
    const NativeRequestHistoryArchive&,const ChainRangePolicy&,const NativeBlockScienceBudget&,
    const NativeAuditLedger&,const uint256& request,const Digest& report_root);
// Recognition ONLY (including nonminimal pushes), never proof acceptance.
// An enrolled connection must not silently discard a known proof domain when
// its caller omitted the opaque whole-body verification seal.
bool HasNativeCandidateBlockScienceEnvelope(const CBlock&);
enum class NativeBlockScienceVerdict {VerifiedCandidate,InvalidBlock,MissingProof,DuplicateProof,
    InvalidEncoding,BudgetExceeded,NativeHistoryHeld,ScienceRejected};
struct NativeBlockScienceCheck;
class VerifiedNativeBlockScience {
    uint256 m_block,m_parent,m_source;size_t m_transactions;
    std::optional<int32_t> m_next_ticket_plan;
    std::optional<int32_t> m_gold_lease_carrier_height;
    std::optional<uint256> m_gold_lease_identity;
    bool m_gold_lease_handover;
    std::vector<std::pair<uint256,uint256>> m_ticket_deposits;
    std::vector<std::pair<uint256,uint256>> m_ticket_targets; // gold_ticket_target.h: fact key, encoded target
    std::vector<VerifiedGoldRosetteClaim> m_rosette_claims;
    std::vector<GoldRosetteClaim> m_rosette_payout;
    std::optional<std::pair<Integer,Integer>> m_verified_gap;
    ChainRangePolicy m_ranges;ChainSciencePolicy m_policy;VerifiedNativeProfiledScience m_science;
    VerifiedNativeBlockScience(uint256 block,uint256 parent,uint256 source,size_t transactions,ChainRangePolicy ranges,
        ChainSciencePolicy policy,VerifiedNativeProfiledScience science,std::optional<int32_t> next_ticket_plan,
        bool gold_lease_handover,std::optional<int32_t> gold_lease_carrier_height,
        std::optional<uint256> gold_lease_identity, std::vector<std::pair<uint256,uint256>> ticket_deposits,
        std::vector<std::pair<uint256,uint256>> ticket_targets,
        std::vector<VerifiedGoldRosetteClaim> rosette_claims, std::vector<GoldRosetteClaim> rosette_payout,
        std::optional<std::pair<Integer,Integer>> verified_gap)
        :m_block(block),m_parent(parent),m_source(source),m_transactions(transactions),
         m_next_ticket_plan(next_ticket_plan),m_gold_lease_carrier_height(gold_lease_carrier_height),
         m_gold_lease_identity(gold_lease_identity),m_gold_lease_handover(gold_lease_handover),
         m_ticket_deposits(std::move(ticket_deposits)),m_ticket_targets(std::move(ticket_targets)),
         m_rosette_claims(std::move(rosette_claims)),
         m_rosette_payout(std::move(rosette_payout)),m_verified_gap(std::move(verified_gap)),m_ranges(ranges),m_policy(policy),m_science(science){}
    friend NativeBlockScienceCheck VerifyNativeCandidateBlockScience(const CCoinsView&,const CBlockIndex&,
        const NativeRequestHistoryArchive&,const CBlock&,const NativeBlockScienceBudget&, NativeGoldRosetteWork*,
        uint32_t*);
    friend FactHistoryStep PrepareNativeBlockScienceForward(const CCoinsView&,const CBlockIndex&,
        const CBlockIndex&,const VerifiedNativeBlockScience&);
    friend TicketSeedCheck DeriveScientificTicketSeed(const CCoinsView&,const CBlockIndex&,
        const ConfirmedTicketRequest&,uint32_t,const VerifiedNativeBlockScience&);
public:
    VerifiedNativeBlockScience(const VerifiedNativeBlockScience&)=default;
    VerifiedNativeBlockScience& operator=(const VerifiedNativeBlockScience&)=default;
    const uint256& Block()const{return m_block;}
    std::span<const GoldRosetteClaim> RosettePayout() const { return m_rosette_payout; }
    MeritDecision GoldWinnerMerit(uint32_t target_q16) const {
        if (!m_verified_gap) return MeritDecision::Below;
        const auto& evidence=m_policy.Definition().evidence;
        return compareMerit(m_verified_gap->first,m_verified_gap->second,Integer{target_q16},
                            Integer{65536},evidence.accuracy,evidence.arithmetic);
    }
    bool AdaptiveTarget()const{return !m_policy.EffectiveParent().IsNull();}
    // Canonical PAID mathematical material only. No block nonce/time/root,
    // signature bytes, arbitrary transaction ordering or report metadata.
    // This removes FREE header rerolls; choosing/withholding different valid
    // scientific facts is still an UNPAID bias/liveness analysis obligation.
    // NOT an unbiased beacon or a replacement for the bootstrap source.
    const uint256& SourceMaterial()const{return m_source;}
    const VerifiedNativeProfiledScience& Science()const{return m_science;}
};
struct NativeBlockScienceCheck {
    NativeBlockScienceVerdict verdict;std::optional<VerifiedNativeBlockScience> candidate;
    std::optional<ReservedScienceVerdict> science;
};
// cs_main held. WHOLE actual candidate block, exact parent and Merkle root,
// one canonical zero-value coinbase proof. Derives BOTH policies from the
// authenticated native genesis and owner/range/ticket from COMPLETE history.
// Sender supplies no target, verifier limits, range, miner or reward address.
// This validates supplied science, NOT legacy/PGN header work, difficulty,
// full-range coverage/audits, transactions, issuance or ConnectBlock admission.
// No mutation, device search or activation. Full history replay cost remains
// explicit; do not put this candidate in a production per-block hot path.
NativeBlockScienceCheck VerifyNativeCandidateBlockScience(const CCoinsView&,const CBlockIndex&,
    const NativeRequestHistoryArchive&,const CBlock&,const NativeBlockScienceBudget&);
// The science a Gold meets at `parent`: `current` with the Gold target of its ticket (gold_ticket_target.h). Without a
// ticket target, `current`. Empty while the history of the start is held.
std::optional<ChainSciencePolicy> NativeGoldTicketScience(const CCoinsView&,const CBlockIndex& parent,
    const NativeRequestHistoryArchive&,const NativeBlockScienceBudget&,const ChainSciencePolicy& current,
    const std::optional<compact_gold_audit::GoldTicketTarget>& ticket);
// `header_target`: for the builder of a block, which cannot know the Gold target of its ticket before this check
// (gold_ticket_target.h). The header target is then not compared but written there, for the builder to set.
NativeBlockScienceCheck VerifyNativeCandidateBlockScience(const CCoinsView&,const CBlockIndex&,
    const NativeRequestHistoryArchive&,const CBlock&,const NativeBlockScienceBudget&, NativeGoldRosetteWork*,
    uint32_t* header_target=nullptr);
// Read-only cold reconstruction. No previous in-memory science seal or wallet
// key is accepted as input. Source must be on the ACTUAL current native branch,
// with its exact retained forward and still-published global claim. Recheck
// full source body/proof against a narrowly masked PRE-source fact view, then
// compare the independently reconstructed forward with native retained bytes.
// Missing/pruned history holds; DB errors propagate. No reward, startup or
// consensus activation, and no assertion of efficient whole-history replay.
NativeBlockScienceCheck RestoreNativePublishedBlockScience(const CCoinsView&,
    const CBlockIndex& current_tip,const CBlockIndex& source,
    const NativeRequestHistoryArchive&,const CBlock&,const NativeBlockScienceBudget&);
// Metadata ONLY, bound to the exact checked block body/hash/transaction count.
// Stage in a private child ONLY AFTER actual native block validation succeeds.
FactHistoryStep PrepareNativeBlockScienceForward(const CCoinsView&,const CBlockIndex&,
    const CBlockIndex&,const VerifiedNativeBlockScience&);
}
