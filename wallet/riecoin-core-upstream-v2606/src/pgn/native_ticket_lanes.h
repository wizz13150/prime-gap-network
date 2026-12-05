#pragma once

#include <pgn/native_compact_gold_reserve.h>
#include <pgn/gold_testnet_scope.h>
#include <array>

#include "native_audit_opening_witness.h"
#include <pgn/candidate_block_science.h>
#include <pgn/native_live_testnet_scope.h>

namespace pgn::core::audit_opening_candidate {

constexpr std::string_view TICKET_LANE_PLAN_TAG{"PGN-TICKET-LANES-1"};
constexpr std::string_view GENESIS_TICKET_LANE_PLAN_TAG{"PGN-GENESIS-TICKET-LANES-1"};
constexpr std::string_view TICKET_REPORT_BATCH_TAG{"PGN-TICKET-REPORTS-1"};
constexpr std::string_view RECOVERY_TICKET_REPORT_BATCH_TAG{"PGN-RECOVERY-REPORTS-1"};

inline std::optional<Digest> TicketReportBatchCoinbaseCommitment(const CTransaction& coinbase, const uint256& chain)
{
    const bool gold = std::any_of(coinbase.vout.begin(), coinbase.vout.end(),
        [](const auto& out) { return IsAuditWitnessTag(out.scriptPubKey, BlockScienceEnvelopeTag); });
    if (gold) return ReadAuditOpeningCoinbaseCommitment(coinbase, TICKET_REPORT_BATCH_TAG);
    // Recovery commitments are bounded to the explicit test chains.
#ifndef PGN_PRIVATE_WIDE_COORDINATION_FIXTURE
    static const auto qa_genesis = *uint256::FromHex("5f77cb446e174f93925967451b133d5ba80ae1d780c625f0f6c907a0614e2009");
    if (chain != qa_genesis && !IsHorizonC3Testnet(chain)) return {};
#endif
    return ReadAuditOpeningCoinbaseCommitment(coinbase, RECOVERY_TICKET_REPORT_BATCH_TAG);
}

struct TicketLanePlan {
    uint64_t first_range{};
    uint32_t rounds{};
    int32_t last_report_height{};
    std::vector<CScript> actors;

    SERIALIZE_METHODS(TicketLanePlan, obj)
    {
        READWRITE(obj.first_range, obj.rounds, obj.last_report_height, obj.actors);
    }
};

struct TicketLaneReport {
    uint64_t range{};
    uint32_t round{};
    CScript actor;
    uint256 report_root;
    Bytes signature;

    SERIALIZE_METHODS(TicketLaneReport, obj)
    {
        READWRITE(obj.range, obj.round, obj.actor, obj.report_root, obj.signature);
    }
};

struct GenesisAuditNonce {
    uint256 nonce;
    Bytes signature;

    SERIALIZE_METHODS(GenesisAuditNonce, obj) { READWRITE(obj.nonce, obj.signature); }
};

inline uint256 GenesisAuditNonceChallenge(const uint256& genesis, const uint256& request,
    const uint256& report, uint32_t slot, const uint256& nonce)
{
    HashWriter message{TaggedHash("PGN/GENESIS-AUDIT-NONCE/1")};
    return (message << genesis << request << report << slot << nonce).GetHash();
}

inline std::optional<TicketLanePlan> DecodeTicketLanePlan(std::span<const unsigned char> witness,
    size_t max_bytes)
{
    if (witness.empty() || witness.size() > max_bytes) return {};
    try {
        DataStream bytes{std::as_bytes(witness)};
        TicketLanePlan plan;
        bytes >> plan.first_range >> plan.rounds >> plan.last_report_height;
        const auto count = ReadCompactSize(bytes);
        if (!count || count > bytes.size() / 2) return {};
        plan.actors.reserve(count);
        for (uint64_t i = 0; i < count; ++i) {
            CScript script;
            bytes >> script;
            if (script.empty()) return {};
            plan.actors.push_back(std::move(script));
        }
        if (bytes.empty()) return plan;
    } catch (const std::ios_base::failure&) {
    }
    return {};
}

struct TicketReportBatchWitness {
    uint256 plan;
    std::vector<TicketLaneReport> reports;
};

inline std::optional<TicketReportBatchWitness> DecodeTicketReportBatch(
    std::span<const unsigned char> witness, size_t max_bytes)
{
    if (witness.empty() || witness.size() > max_bytes) return {};
    try {
        DataStream bytes{std::as_bytes(witness)};
        TicketReportBatchWitness batch;
        bytes >> batch.plan;
        const auto count = ReadCompactSize(bytes);
        constexpr size_t minimum_row = 8 + 4 + 2 + 32 + 2;
        if (batch.plan.IsNull() || !count || count > bytes.size() / minimum_row) return {};
        batch.reports.reserve(count);
        for (uint64_t i = 0; i < count; ++i) {
            TicketLaneReport report;
            bytes >> report;
            if (report.actor.empty() || report.signature.empty()) return {};
            batch.reports.push_back(std::move(report));
        }
        if (bytes.empty()) return batch;
    } catch (const std::ios_base::failure&) {
    }
    return {};
}

inline Digest TicketReportBatchRoot(std::span<const TicketLaneReport> reports, const uint256& chain,
    const uint256& parent, const uint256& plan)
{
    DataStream bytes;
    bytes << std::string{"PGN_TICKET_REPORT_BATCH_V1"} << chain << parent << plan;
    WriteCompactSize(bytes, reports.size());
    for (const auto& report : reports) bytes << report;
    return AuditSha({reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size()});
}

inline Digest TicketLanePlanRoot(const TicketLanePlan& plan, const uint256& chain, const uint256& parent)
{
    DataStream bytes;
    bytes << std::string{"PGN_TICKET_LANES_V1"} << chain << parent << plan;
    return AuditSha({reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size()});
}

inline Digest GenesisTicketLanePlanRoot(const TicketLanePlan& plan)
{
    DataStream bytes;
    // The plan is in the genesis coinbase. Its proof cannot also include the
    // hash of that coinbase. Report and ticket identities still bind genesis.
    bytes << std::string{"PGN_GENESIS_TICKET_LANES_V1"} << plan;
    return AuditSha({reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size()});
}

inline bool VerifyTicketCommitmentBlock(const CBlockIndex& index, const CBlock& block)
{
    if (!index.IsValid(BLOCK_VALID_SCRIPTS) || index.GetBlockHash() != block.GetHash() ||
        std::any_of(block.vtx.begin(), block.vtx.end(), [](const auto& tx) { return !tx; })) return false;
    bool mutated = false;
    return BlockMerkleRoot(block, &mutated) == block.hashMerkleRoot && !mutated;
}

// Anchoring one plan lets any peer reconstruct the same exclusive mapping.
// A certificate is valid for one canonical branch and inclusive height window.
class VerifiedTicketLanes {
    static std::optional<GoldReserveLayout> Reserve(const uint256& chain, uint64_t domain_end)
    {
        static const auto enabled_chain = *uint256::FromHex("7c588b74c90e113ed32fcbe2f0ad9407e3b1d90ebe67b421cce2b35c2948e21f");
        return (chain == enabled_chain || pgn::core::UsesGoldTestnet(chain))
            ? GoldReserveLayout::ForDomain(domain_end) : std::nullopt;
    }

    static uint64_t OrdinaryLimit(const uint256& chain, uint64_t domain_end)
    {
        const auto reserve = Reserve(chain, domain_end);
        return reserve ? reserve->OrdinaryLimit() : domain_end;
    }

public:
    static std::optional<VerifiedTicketLanes> VerifyGenesis(const CBlockIndex& tip,
        const CBlock& genesis, const uint256& chain, TicketLanePlan plan, uint64_t range_domain_end)
    {
        const auto* anchor = tip.GetAncestor(0);
        if (!anchor || !anchor->phashBlock || chain.IsNull() || anchor->GetBlockHash() != chain ||
            genesis.vtx.size() != 1 || !genesis.vtx.front() || !genesis.vtx.front()->IsCoinBase() ||
            !VerifyTicketCommitmentBlock(*anchor, genesis)) return {};
        return VerifyGenesisCoinbase(*genesis.vtx.front(), chain, std::move(plan), range_domain_end);
    }

    static std::optional<VerifiedTicketLanes> VerifyGenesis(const CBlockIndex& tip,
        const VerifiedNativeRequestBlock& genesis, TicketLanePlan plan, uint64_t range_domain_end)
    {
        const auto* anchor=tip.GetAncestor(0);
        if(!anchor||!anchor->phashBlock||genesis.Height()!=0||genesis.Block()!=genesis.Chain()||
            anchor->GetBlockHash()!=genesis.Chain()||!genesis.Coinbase()) return {};
        return VerifyGenesisCoinbase(*genesis.Coinbase(), genesis.Chain(), std::move(plan), range_domain_end);
    }

private:
    static std::optional<VerifiedTicketLanes> VerifyGenesisCoinbase(const CTransaction& coinbase,
        const uint256& chain, TicketLanePlan plan, uint64_t range_domain_end)
    {
        if (!ValidPlan(plan, 0, OrdinaryLimit(chain, range_domain_end))) return {};
        const auto commitment = ReadAuditOpeningCoinbaseCommitment(
            coinbase, GENESIS_TICKET_LANE_PLAN_TAG);
        if (!commitment || *commitment != GenesisTicketLanePlanRoot(plan)) return {};
        return VerifiedTicketLanes{std::move(plan), chain, chain, 0, range_domain_end};
    }

public:
    static std::optional<VerifiedTicketLanes> Verify(const CCoinsView& view, const CBlockIndex& tip,
        int32_t height, const CBlock& block, TicketLanePlan plan, uint64_t range_domain_end)
    {
        const auto* anchor = tip.GetAncestor(height);
        if (!anchor || !anchor->pprev || block.vtx.empty() || !block.vtx.front() ||
            !VerifyTicketCommitmentBlock(*anchor, block)) return {};
        return VerifyCoinbase(view, tip, *anchor, *block.vtx.front(), std::move(plan), range_domain_end);
    }

    static std::optional<VerifiedTicketLanes> Verify(const CCoinsView& view, const CBlockIndex& tip,
        const VerifiedNativeRequestBlock& block, TicketLanePlan plan, uint64_t range_domain_end)
    {
        const auto* anchor = tip.GetAncestor(block.Height());
        const auto head = view.GetPgnFactHead();
        if (!anchor || !anchor->phashBlock || !anchor->pprev || !head || head->chain != block.Chain() ||
            anchor->GetBlockHash() != block.Block() || !block.Coinbase()) return {};
        return VerifyCoinbase(view, tip, *anchor, *block.Coinbase(), std::move(plan), range_domain_end);
    }

private:
    static bool ValidPlan(const TicketLanePlan& plan, int32_t anchor_height, uint64_t range_domain_end)
    {
        return plan.last_report_height > anchor_height && plan.rounds && !plan.actors.empty() &&
            plan.first_range < range_domain_end &&
            plan.rounds <= (range_domain_end - plan.first_range) / plan.actors.size() &&
            std::is_sorted(plan.actors.begin(), plan.actors.end()) &&
            std::adjacent_find(plan.actors.begin(), plan.actors.end()) == plan.actors.end() &&
            std::none_of(plan.actors.begin(), plan.actors.end(), [](const CScript& actor) { return actor.empty(); });
    }

    static std::optional<VerifiedTicketLanes> VerifyCoinbase(const CCoinsView& view, const CBlockIndex& tip,
        const CBlockIndex& anchor, const CTransaction& coinbase, TicketLanePlan plan, uint64_t range_domain_end)
    {
        const auto head = view.GetPgnFactHead();
        if (!head || head->tip != tip.GetBlockHash() || view.GetBestBlock() != head->tip ||
            anchor.nHeight < 1 || !ValidPlan(plan, anchor.nHeight, OrdinaryLimit(head->chain, range_domain_end))) return {};
        const auto commitment = ReadAuditOpeningCoinbaseCommitment(coinbase, TICKET_LANE_PLAN_TAG);
        if (!commitment || *commitment != TicketLanePlanRoot(plan, head->chain, anchor.pprev->GetBlockHash())) return {};
        return VerifiedTicketLanes{std::move(plan), head->chain, anchor.GetBlockHash(), anchor.nHeight, range_domain_end};
    }

public:
    std::optional<size_t> LaneIndex(const CScript& actor) const
    {
        const auto lane = std::lower_bound(m_plan.actors.begin(), m_plan.actors.end(), actor);
        if (lane == m_plan.actors.end() || *lane != actor) return {};
        return static_cast<size_t>(lane - m_plan.actors.begin());
    }

    std::optional<uint64_t> Range(const CScript& actor, uint32_t round) const
    {
        const auto lane = LaneIndex(actor);
        return lane ? RangeForLane(*lane, round) : std::nullopt;
    }

    // The logical lane defines the numeric range. Its authorization is a
    // separate operation whose result must be checked before using the lane.
    std::optional<uint64_t> RangeForLane(size_t lane, uint32_t round) const
    {
        if (lane >= m_plan.actors.size()) return {};
        if (round < m_plan.rounds) {
            const auto ordinal=uint64_t(round)*m_plan.actors.size()+lane;
            if (!pgn::core::UsesGoldTestnet(m_chain)) return m_plan.first_range+ordinal;
            constexpr auto window=pgn::core::GoldTestnetWindow;
            const uint64_t start=ordinal/window*window;
            const auto count=std::min(window,uint64_t(m_plan.rounds)*uint64_t(m_plan.actors.size())-start);
            struct ShuffledWindow {
                uint256 chain,anchor;
                uint64_t first{}, size{};
                std::array<uint64_t,window> order{};
            };
            static thread_local ShuffledWindow previous;
            const uint64_t first=m_plan.first_range+start;
            if (previous.chain!=m_chain || previous.anchor!=m_anchor || previous.first!=first || previous.size!=count) {
                previous={m_chain,m_anchor,first,count,{}};
                for (uint64_t i=0;i<count;++i) previous.order[i]=first+i;
                uint64_t draw=0;
                for (uint64_t n=count;n>1;--n) {
                    // Unsigned wrap gives 2^64 modulo n. The accepted interval
                    // therefore contains the same number of values per index.
                    const uint64_t threshold=(uint64_t{0}-n)%n;
                    uint64_t sample;
                    do {
                        HashWriter writer{TaggedHash("PGN/TRIAL/TICKET-WINDOW/1")};
                        sample=(writer<<m_chain<<m_anchor<<first<<count<<draw++).GetHash().GetUint64(0);
                    } while (sample<threshold);
                    std::swap(previous.order[n-1],previous.order[sample%n]);
                }
            }
            return previous.order[ordinal-start];
        }
        if (const auto reserve = Reserve(m_chain, m_domain_end))
            return reserve->Range(m_anchor_height, m_plan.rounds, round, m_plan.actors.size(), lane);
        return {};
    }

    const uint256& Chain() const { return m_chain; }
    const uint256& Anchor() const { return m_anchor; }
    int32_t AnchorHeight() const { return m_anchor_height; }
    uint64_t FirstOrdinaryRange() const { return m_plan.first_range; }
    uint32_t OrdinaryRounds() const { return m_plan.rounds; }
    const std::vector<CScript>& Actors() const { return m_plan.actors; }

    bool CanStartSuccessor(const TicketLanePlan& next, int32_t carrier_height, uint64_t range_end) const
    {
        return carrier_height > m_anchor_height && next.first_range == EndRange() &&
            ValidPlan(next,carrier_height,OrdinaryLimit(m_chain,range_end));
    }

    int32_t LastReportHeight() const
    {
        // This Gold-only testnet reserved a disjoint set of initial ranges,
        // but its genesis plan expired at height 8 without a successor. The
        // reserved rounds still bound work. Do not use the block clock to
        // revoke them or strand off-chain audits before they can settle.
        static const auto gold_testnet = *uint256::FromHex(
            "6946ce3f375015d9d46be327f5039a1fd80f40a7bf0cc8c167d309232a2f66da");
        if (m_anchor_height == 0 && m_chain == gold_testnet) return std::numeric_limits<int32_t>::max();
        return m_plan.last_report_height;
    }

    uint256 RequestIdentity(uint64_t range) const
    {
        HashWriter identity{TaggedHash("PGN/TICKET-LANE-REQUEST/1")};
        return (identity << m_chain << m_anchor << range).GetHash();
    }

    uint256 TicketIdentity(uint64_t range) const
    {
        HashWriter identity{TaggedHash("PGN/TICKET-LANE-TICKET/1")};
        return (identity << RequestIdentity(range)).GetHash();
    }

    uint256 ReportIdentity(uint64_t range, const uint256& report_root) const
    {
        DataStream bytes;
        bytes << std::string{"PGN_TICKET_LANE_REPORT_V1"} << m_chain << m_anchor << range << report_root;
        return *uint256::FromHex(HexStr(AuditSha({reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size()})));
    }

    bool VerifyReport(const CBlockIndex& parent, const CScript& actor, uint32_t round, uint64_t range,
        const uint256& report_root, const Bytes& signature, ScriptWorkBudget budget) const
    {
        if (!IsOnBranch(parent) || int64_t(parent.nHeight) + 1 > LastReportHeight() ||
            report_root.IsNull() || Range(actor, round) != std::optional{range}) return false;
        return VerifyScriptWork({m_chain, ReportIdentity(range, report_root), m_anchor}, actor, signature,
                                budget).proof.has_value();
    }

    std::optional<VerifiedGenesisAuditSeed> VerifyGenesisAuditNonces(const CBlockIndex& parent,
        const TicketLaneReport& report, const std::array<GenesisAuditNonce, 2>& quotes,
        ScriptWorkBudget budget, const CBlockIndex* signing_parent=nullptr) const
    {
        if (!signing_parent) signing_parent=&parent;
        if (m_anchor_height != 0 || m_plan.actors.size() < 3 || !signing_parent->phashBlock ||
            parent.GetAncestor(signing_parent->nHeight)!=signing_parent ||
            !VerifyReport(parent, report.actor, report.round, report.range, report.report_root,
                          report.signature, budget) ||
            quotes[0].nonce.IsNull() || quotes[1].nonce.IsNull() || quotes[0].nonce == quotes[1].nonce) return {};

        const auto owner = std::lower_bound(m_plan.actors.begin(), m_plan.actors.end(), report.actor);
        const auto owner_index = size_t(owner - m_plan.actors.begin());
        const auto request = RequestIdentity(report.range);
        std::array<CScript,2> auditors;
        for (uint32_t slot = 0; slot < quotes.size(); ++slot) {
            const auto& quote = quotes[slot];
            auto& auditor = auditors[slot];
            auditor = m_plan.actors[(owner_index + 1 + slot) % m_plan.actors.size()];
            const auto challenge = GenesisAuditNonceChallenge(m_chain, request, report.report_root, slot, quote.nonce);
            if (!VerifyScriptWork({m_chain, challenge, m_anchor}, auditor, quote.signature, budget).proof) return {};
        }
        HashWriter seed{TaggedHash("PGN/GENESIS-AUDIT-SEED/1")};
        const auto digest=(seed << m_chain << request << report.report_root << quotes[0].nonce << quotes[1].nonce).GetHash();
        return VerifiedGenesisAuditSeed{m_chain, signing_parent->GetBlockHash(), request, report.report_root,
                                        digest, std::move(auditors)};
    }

    bool CanFollow(const CBlockIndex& tip, std::span<const VerifiedTicketLanes> previous_plans,
        const std::set<uint64_t>& committed_ranges) const
    {
        if (!IsOnBranch(tip)) return false;
        const auto committed = committed_ranges.lower_bound(m_plan.first_range);
        if (committed != committed_ranges.end() && *committed < EndRange()) return false;
        return std::all_of(previous_plans.begin(), previous_plans.end(), [&](const auto& previous) {
            if (!previous.IsOnBranch(tip) || m_chain != previous.m_chain ||
                m_anchor_height <= previous.m_anchor_height) return false;
            const bool overlap = m_plan.first_range < previous.EndRange() && previous.m_plan.first_range < EndRange();
            return !overlap || m_anchor_height > previous.LastReportHeight();
        });
    }

private:
    bool IsOnBranch(const CBlockIndex& tip) const
    {
        const auto* ancestor = tip.GetAncestor(m_anchor_height);
        return ancestor && ancestor->IsValid(BLOCK_VALID_SCRIPTS) && ancestor->GetBlockHash() == m_anchor;
    }

    uint64_t EndRange() const { return m_plan.first_range + uint64_t(m_plan.rounds) * m_plan.actors.size(); }

    VerifiedTicketLanes(TicketLanePlan plan, uint256 chain, uint256 anchor, int32_t height, uint64_t domain_end) :
        m_plan{std::move(plan)}, m_chain{chain}, m_anchor{anchor}, m_anchor_height{height}, m_domain_end{domain_end} {}

    TicketLanePlan m_plan;
    uint256 m_chain;
    uint256 m_anchor;
    int32_t m_anchor_height;
    uint64_t m_domain_end;
};

// Report roots become public before the next canonical seed exists.
// The set of earlier ranges comes from the locally verified branch state.
class VerifiedTicketReportBatch {
public:
    struct Challenge {
        uint256 seed;
        std::array<std::array<uint32_t, 5>, 2> partitions;
    };

    static bool VerifyCandidate(const CBlockIndex& parent, const VerifiedTicketLanes& lanes,
        std::span<const TicketLaneReport> reports, const std::set<uint64_t>& earlier_ranges, ScriptWorkBudget budget)
    {
        if (reports.empty()) return false;
        std::optional<uint64_t> previous;
        for (const auto& report : reports) {
            if ((previous && report.range <= *previous) || earlier_ranges.contains(report.range) ||
                !lanes.VerifyReport(parent, report.actor, report.round, report.range, report.report_root,
                                    report.signature, budget)) return false;
            previous = report.range;
        }
        return true;
    }

    static std::optional<VerifiedTicketReportBatch> Verify(const CCoinsView& view, const CBlockIndex& tip,
        int32_t height, const CBlock& block, const VerifiedTicketLanes& lanes,
        std::span<const TicketLaneReport> reports, const std::set<uint64_t>& earlier_ranges, ScriptWorkBudget budget)
    {
        const auto* anchor = tip.GetAncestor(height);
        if (!anchor || !anchor->pprev || block.vtx.empty() || !block.vtx.front() ||
            !VerifyTicketCommitmentBlock(*anchor, block)) return {};
        return VerifyCoinbase(view, tip, *anchor, *block.vtx.front(), lanes, reports, earlier_ranges, budget);
    }

    static std::optional<VerifiedTicketReportBatch> Verify(const CCoinsView& view, const CBlockIndex& tip,
        const VerifiedNativeRequestBlock& block, const VerifiedTicketLanes& lanes,
        std::span<const TicketLaneReport> reports, const std::set<uint64_t>& earlier_ranges, ScriptWorkBudget budget)
    {
        const auto* anchor = tip.GetAncestor(block.Height());
        if (!anchor || !anchor->phashBlock || !anchor->pprev || block.Chain() != lanes.Chain() ||
            anchor->GetBlockHash() != block.Block() || !block.Coinbase()) return {};
        return VerifyCoinbase(view, tip, *anchor, *block.Coinbase(), lanes, reports, earlier_ranges, budget);
    }

private:
    static std::optional<VerifiedTicketReportBatch> VerifyCoinbase(const CCoinsView& view, const CBlockIndex& tip,
        const CBlockIndex& anchor, const CTransaction& coinbase, const VerifiedTicketLanes& lanes,
        std::span<const TicketLaneReport> reports, const std::set<uint64_t>& earlier_ranges, ScriptWorkBudget budget)
    {
        const auto head = view.GetPgnFactHead();
        if (!head || head->chain != lanes.Chain() ||
            head->tip != tip.GetBlockHash() || view.GetBestBlock() != head->tip ||
            anchor.nHeight < 1) return {};
        const auto digest = TicketReportBatchCoinbaseCommitment(coinbase, head->chain);
        if (!digest || *digest != TicketReportBatchRoot(reports, head->chain, anchor.pprev->GetBlockHash(), lanes.Anchor()) ||
            !VerifyCandidate(*anchor.pprev, lanes, reports, earlier_ranges, budget)) return {};
        std::map<uint64_t, ConfirmedReport> verified;
        for (const auto& report : reports) {
            NativeReportCommitment commitment{lanes.RequestIdentity(report.range), lanes.TicketIdentity(report.range),
                                               report.report_root, lanes.Anchor(), report.signature};
            verified.emplace(report.range, ConfirmedReport{std::move(commitment), report.actor});
        }
        return VerifiedTicketReportBatch{anchor.nHeight, lanes.AnchorHeight(), head->chain,
                                         anchor.GetBlockHash(), std::move(verified)};
    }

public:
    std::optional<uint256> ReportRoot(uint64_t range) const
    {
        const auto item=m_reports.find(range);
        if(item==m_reports.end())return {};
        return item->second.commitment.root;
    }

    std::optional<Challenge> AuditChallenge(const CBlockIndex& tip, uint64_t range) const
    {
        if (tip.nHeight <= m_height) return {};
        const auto* report_block = tip.GetAncestor(m_height);
        const auto* seed_block = tip.GetAncestor(m_height + 1);
        const auto known = m_reports.find(range);
        if (!report_block || report_block->GetBlockHash() != m_anchor ||
            !seed_block || !seed_block->IsValid(BLOCK_VALID_SCRIPTS) || known == m_reports.end()) return {};
        const auto& seed = seed_block->GetBlockHash();
        return Challenge{seed, NativeAuditPartitions(known->second.commitment.root, seed)};
    }

    std::optional<NativeReportAudit> MakeAuditReport(const CCoinsView& view, const CBlockIndex& tip,
        const ChainRangePolicy& range_policy, uint64_t range) const
    {
        if (range_policy.Chain() != m_chain || !ChainRangePolicyOnBranch(view, tip, range_policy) ||
            !AuditChallenge(tip, range)) return {};
        const auto& definition = range_policy.Definition();
        if (Integer{range} >= definition.slots) return {};
        const auto& report = m_reports.at(range);
        Integer start = definition.origin + definition.width * range;
        Integer end = start + definition.width;
        if (definition.limit && end > *definition.limit) end = *definition.limit;
        if (end <= start) return {};
        Digest ticket;
        std::copy(report.commitment.ticket.begin(), report.commitment.ticket.end(), ticket.begin());
        NativeReportAudit audit{ConfirmedNativeReport{report.commitment, m_anchor, m_height}, report.actor,
                                RangeContract{ticket, start, end - start, 100}};
        audit.planned_lane = m_plan_height;
        return audit;
    }

    struct AuditProjection {
        std::set<uint256> reports, inserted;
    };

    std::optional<AuditProjection> ProjectAuditReports(NativeAuditLedger& ledger, const CCoinsView& view, const CBlockIndex& tip,
        const ChainRangePolicy& policy) const
    {
        if(ledger.audit_chain!=m_chain)return {};
        std::map<uint256,NativeReportAudit> pending;
        AuditProjection projection;
        for(const auto& [range,item]:m_reports){
            const auto& id=item.commitment.request;
            auto report=MakeAuditReport(view,tip,policy,range);
            if(!report||!projection.reports.insert(id).second)return {};
            const auto existing=ledger.find(id);
            if(existing==ledger.end()){
                pending.emplace(id,std::move(*report));
                projection.inserted.insert(id);
                continue;
            }
            const auto& prior=existing->second;
            if(prior.report.block!=report->report.block||prior.report.height!=report->report.height||
               prior.report.commitment.root!=report->report.commitment.root||
               prior.report.commitment.ticket!=report->report.commitment.ticket||
               prior.report.commitment.parent!=report->report.commitment.parent||
               prior.report.commitment.signature!=report->report.commitment.signature||
               prior.planned_lane!=report->planned_lane||prior.owner!=report->owner||prior.range.start!=report->range.start||
               prior.range.length!=report->range.length||prior.range.segments!=report->range.segments)return {};
        }
        ledger.merge(pending);
        return projection;
    }

private:
    struct ConfirmedReport {
        NativeReportCommitment commitment;
        CScript actor;
    };

    VerifiedTicketReportBatch(int32_t height, int32_t plan_height, uint256 chain, uint256 anchor,
        std::map<uint64_t, ConfirmedReport> reports) :
        m_height{height}, m_plan_height{plan_height}, m_chain{chain}, m_anchor{anchor}, m_reports{std::move(reports)} {}

    int32_t m_height;
    int32_t m_plan_height;
    uint256 m_chain;
    uint256 m_anchor;
    std::map<uint64_t, ConfirmedReport> m_reports;
};

} // namespace pgn::core::audit_opening_candidate
