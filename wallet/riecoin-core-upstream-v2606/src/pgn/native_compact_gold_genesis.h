// MIT. The compact-proof testnet publishes its native lane plan in genesis.
#pragma once

#include "native_compact_gold_audit_projection.h"

#include <crypto/common.h>
#include <pgn/candidate_block_bootstrap.h>
#include <pgn/native_gold_plan_state.h>

namespace pgn::core::compact_gold_audit {

inline constexpr std::string_view GenesisPlanTag{"PGN-GOLD-AUDIT-GENESIS-1"};
inline constexpr std::string_view SuccessorPlanTag{"PGN-GOLD-NEXT-LANES-1"};
inline constexpr std::string_view PlanApprovalTag{"PGN-GOLD-LANE-APPROVALS-1"};
inline constexpr size_t MaximumGenesisPlanBytes = 8192;
inline constexpr size_t MaximumSuccessorPlanBytes = 65536;
inline constexpr size_t MaximumPlanApprovalBytes = 131072;
inline constexpr int32_t PreviousGoldPlanParents = 3;

inline std::optional<CScript> BuildGenesisPlanScript(const audit_opening_candidate::TicketLanePlan& plan)
{
    DataStream stream;
    stream << plan;
    if (stream.size() > MaximumGenesisPlanBytes) return {};
    const auto* data = reinterpret_cast<const uint8_t*>(stream.data());
    return CScript{} << OP_RETURN << std::vector<uint8_t>{GenesisPlanTag.begin(),GenesisPlanTag.end()}
                     << std::vector<uint8_t>{data,data+stream.size()};
}

inline bool HasEmbeddedPlanTag(const CTransaction& coinbase, std::string_view tag)
{
    for (const auto& output : coinbase.vout) {
        CScript::const_iterator cursor;
        opcodetype opcode;
        if (wire_detail::IsTag(output.scriptPubKey,cursor,opcode,tag)) return true;
    }
    return false;
}

inline bool HasGenesisPlan(const CTransaction& genesis)
{
    return HasEmbeddedPlanTag(genesis,GenesisPlanTag);
}

inline std::optional<audit_opening_candidate::TicketLanePlan> ReadEmbeddedTicketPlan(
    const CTransaction& coinbase, ScriptWorkBudget budget, std::string_view tag)
{
    const size_t limit = tag == GenesisPlanTag ? MaximumGenesisPlanBytes : MaximumSuccessorPlanBytes;
    std::optional<audit_opening_candidate::TicketLanePlan> result;
    for (const auto& output : coinbase.vout) {
        const auto& script = output.scriptPubKey;
        CScript::const_iterator cursor;
        opcodetype opcode;
        if (!wire_detail::IsTag(script,cursor,opcode,tag)) continue;
        if (result || output.nValue != 0 || opcode != tag.size() ||
            size_t(script.end()-cursor) > limit+5) return {};
        std::vector<uint8_t> bytes;
        if (!script.GetOp(cursor,opcode,bytes) || cursor != script.end() || !CheckMinimalPush(bytes,opcode) ||
            bytes.empty() || bytes.size() > limit) return {};
        try {
            DataStream stream{std::as_bytes(std::span{bytes})};
            audit_opening_candidate::TicketLanePlan plan;
            stream >> plan.first_range >> plan.rounds >> plan.last_report_height;
            const auto count = ReadCompactSize(stream);
            if (!count || count > stream.size()/2) return {};
            plan.actors.reserve(static_cast<size_t>(count));
            for (uint64_t i = 0; i < count; ++i) plan.actors.push_back(wire_detail::ReadScript(stream,budget.script_bytes));
            if (!stream.empty() || !std::is_sorted(plan.actors.begin(),plan.actors.end()) ||
                std::adjacent_find(plan.actors.begin(),plan.actors.end()) != plan.actors.end()) return {};
            result = std::move(plan);
        } catch (const std::ios_base::failure&) {
            return {};
        }
    }
    return result;
}

inline std::optional<audit_opening_candidate::TicketLanePlan> ReadGenesisPlan(
    const CTransaction& coinbase, ScriptWorkBudget budget)
{
    return ReadEmbeddedTicketPlan(coinbase,budget,GenesisPlanTag);
}

inline std::optional<audit_opening_candidate::VerifiedTicketLanes> ReadVerifiedGenesisPlan(const CCoinsView& view,
    const CBlockIndex& tip, const NativeRequestHistoryArchive& history, RequestHistoryArchiveBudget archive_budget,
    const ChainRangePolicy& policy, ScriptWorkBudget scripts)
{
    if (!ChainRangePolicyOnBranch(view,tip,policy) ||
        policy.Definition().slots > std::numeric_limits<uint64_t>::max()) return {};
    const auto genesis = history.Load(view,tip,0,archive_budget).block;
    if (!genesis || !genesis->Coinbase() || genesis->Chain() != policy.Chain() ||
        !std::ranges::any_of(genesis->Coinbase()->vout,[](const auto& out) {
            return out.nValue == 0 && out.scriptPubKey == NativeGoldOnlyGenesisMarker();
        })) return {};
    const auto plan = ReadGenesisPlan(*genesis->Coinbase(),scripts);
    if (!plan) return {};
    // The existing native roster/coverage proof still verifies its canonical
    // commitment. The only change is where its public bytes come from.
    return audit_opening_candidate::VerifiedTicketLanes::VerifyGenesis(
        tip,*genesis,*plan,policy.Definition().slots.convert_to<uint64_t>());
}

inline uint256 GoldPlanFactKey(const uint256& chain, const uint256& block)
{
    HashWriter writer{TaggedHash("PGN/GOLD/TICKET-PLAN-FACT/1")};
    return (writer << chain << block).GetHash();
}

inline uint256 EncodeGoldPlanHeight(int32_t height)
{
    return EncodeGoldPlanState({height, std::nullopt});
}

// Each Gold records the plan active immediately after it in derived Core
// state. Undo drops the losing block's key and needs no mutable global pointer.
inline std::optional<GoldPlanState> GoldPlanStateAt(const CCoinsView& view, const CBlockIndex& tip,
    const CBlockIndex& assignment_parent, const uint256& chain)
{
    const auto head = view.GetPgnFactHead();
    if (!head || head->chain != chain || !tip.phashBlock || head->tip != tip.GetBlockHash() ||
        head->tip != view.GetBestBlock() || assignment_parent.nHeight < 0 ||
        !assignment_parent.phashBlock || tip.GetAncestor(assignment_parent.nHeight) != &assignment_parent) return {};
    if (!assignment_parent.nHeight) return assignment_parent.GetBlockHash() == chain ? std::optional{GoldPlanState{0, std::nullopt}} : std::nullopt;
    const auto& parent_hash = assignment_parent.GetBlockHash();
    const auto fact = view.GetPgnFact(GoldPlanFactKey(chain,parent_hash));
    if (!fact || fact->block != parent_hash) return {};
    return DecodeGoldPlanState(fact->work, assignment_parent.nHeight);
}

inline std::optional<int32_t> GoldPlanHeightAt(const CCoinsView& view, const CBlockIndex& tip,
    const CBlockIndex& assignment_parent, const uint256& chain)
{
    const auto state = GoldPlanStateAt(view, tip, assignment_parent, chain);
    return state ? std::optional{state->plan_height} : std::nullopt;
}

using GoldPlanCache = std::map<int32_t,audit_opening_candidate::VerifiedTicketLanes>;

inline const audit_opening_candidate::VerifiedTicketLanes* ReadGoldPlanAt(const CCoinsView& view,
    const CBlockIndex& tip, const CBlockIndex& assignment_parent, const NativeRequestHistoryArchive& history,
    RequestHistoryArchiveBudget archive, const ChainRangePolicy& policy, ScriptWorkBudget scripts, GoldPlanCache& cache)
{
    const auto height = GoldPlanHeightAt(view,tip,assignment_parent,policy.Chain());
    if (!height) return nullptr;
    const auto* anchor = assignment_parent.GetAncestor(*height);
    if (!anchor || !anchor->phashBlock) return nullptr;
    if (const auto existing = cache.find(*height); existing != cache.end())
        return existing->second.Anchor() == anchor->GetBlockHash() ? &existing->second : nullptr;
    const auto verified = [&]() -> std::optional<audit_opening_candidate::VerifiedTicketLanes> {
        if (*height == 0) return ReadVerifiedGenesisPlan(view,tip,history,archive,policy,scripts);
        if (!ChainRangePolicyOnBranch(view,tip,policy) ||
            policy.Definition().slots > std::numeric_limits<uint64_t>::max()) return {};
        const auto stored = history.Load(view,tip,*height,archive).block;
        if (!stored || !stored->Coinbase() || stored->Block() != anchor->GetBlockHash()) return {};
        const auto plan = ReadEmbeddedTicketPlan(*stored->Coinbase(),scripts,SuccessorPlanTag);
        if (!plan) return {};
        return audit_opening_candidate::VerifiedTicketLanes::Verify(view,tip,*stored,*plan,
            policy.Definition().slots.convert_to<uint64_t>());
    }();
    if (!verified) return nullptr;
    return &cache.emplace(*height,*verified).first->second;
}

inline const CBlockIndex* PreviousGoldPlanParent(const CBlockIndex& assignment,
    int32_t current_plan_height)
{
    if (current_plan_height <= 0 || current_plan_height > assignment.nHeight ||
        assignment.nHeight-current_plan_height >= PreviousGoldPlanParents) return nullptr;
    return assignment.GetAncestor(current_plan_height-1);
}

inline const audit_opening_candidate::VerifiedTicketLanes* ReadGoldPlanForRequest(const CCoinsView& view,
    const CBlockIndex& tip, const CBlockIndex& assignment_parent, const NativeRequestHistoryArchive& history,
    RequestHistoryArchiveBudget archive, const ChainRangePolicy& policy, ScriptWorkBudget scripts,
    uint64_t range, const uint256& request, GoldPlanCache& cache)
{
    const auto* active = ReadGoldPlanAt(view,tip,assignment_parent,history,archive,policy,scripts,cache);
    if (!active || active->RequestIdentity(range) == request) return active;
    const auto* previous = PreviousGoldPlanParent(assignment_parent,active->AnchorHeight());
    if (!previous) return nullptr;
    const auto* plan = ReadGoldPlanAt(view,tip,*previous,history,archive,policy,scripts,cache);
    return plan && plan->RequestIdentity(range) == request ? plan : nullptr;
}

// An incumbent approval accepts an exact roster and coverage, from one
// previous plan at one proposed carrier parent. It cannot authorize a fork or
// turn a report signature into an admission vote.
inline uint256 GoldPlanApproval(const uint256& chain, const uint256& previous,
    const uint256& parent, const Digest& plan_root)
{
    HashWriter writer{TaggedHash("PGN/GOLD/TICKET-PLAN-APPROVAL/1")};
    return (writer << chain << previous << parent << plan_root).GetHash();
}

inline bool VerifyGoldPlanApprovals(const CTransaction& coinbase,
    const audit_opening_candidate::VerifiedTicketLanes& previous, const uint256& parent,
    const Digest& root, ScriptWorkBudget budget)
{
    const auto& incumbents = previous.Actors();
    const size_t quorum = incumbents.size()*2/3+1;
    const auto challenge = GoldPlanApproval(previous.Chain(),previous.Anchor(),parent,root);
    bool verified = false;
    for (const auto& output : coinbase.vout) {
        const auto& script = output.scriptPubKey;
        CScript::const_iterator cursor;
        opcodetype opcode;
        if (!wire_detail::IsTag(script,cursor,opcode,PlanApprovalTag)) continue;
        if (verified || output.nValue != 0 || opcode != PlanApprovalTag.size() ||
            size_t(script.end()-cursor) > MaximumPlanApprovalBytes+5) return false;
        std::vector<uint8_t> bytes;
        if (!script.GetOp(cursor,opcode,bytes) || cursor != script.end() || !CheckMinimalPush(bytes,opcode) ||
            bytes.empty() || bytes.size() > MaximumPlanApprovalBytes) return false;
        try {
            DataStream stream{std::as_bytes(std::span{bytes})};
            const auto count = ReadCompactSize(stream);
            if (count < quorum || count > incumbents.size() || count > stream.size()/2) return false;
            size_t next_index = 0;
            for (size_t vote = 0; vote < count; ++vote) {
                const auto index = ReadCompactSize(stream);
                if (index < next_index || index >= incumbents.size()) return false;
                const auto signature = wire_detail::ReadBytes(stream,budget.signature_bytes);
                if (!VerifyScriptWork({previous.Chain(),challenge,parent},incumbents[index],signature,budget).proof)
                    return false;
                next_index = index+1;
            }
            if (!stream.empty()) return false;
        } catch (const std::ios_base::failure&) { return false; }
        verified = true;
    }
    return verified;
}

inline std::optional<int32_t> NextGoldPlanHeight(const CCoinsView& view, const CBlockIndex& parent,
    const CTransaction& coinbase, const NativeRequestHistoryArchive& history, RequestHistoryArchiveBudget archive,
    const ChainRangePolicy& policy, ScriptWorkBudget budget)
{
    using namespace audit_opening_candidate;
    const bool changes = HasEmbeddedPlanTag(coinbase,SuccessorPlanTag) || HasEmbeddedPlanTag(coinbase,PlanApprovalTag) ||
        HasEmbeddedPlanTag(coinbase,TICKET_LANE_PLAN_TAG);
    if (!changes) return GoldPlanHeightAt(view,parent,parent,policy.Chain());
    if (parent.nHeight == std::numeric_limits<int32_t>::max() ||
        policy.Definition().slots > std::numeric_limits<uint64_t>::max()) return {};
    GoldPlanCache plans;
    const auto* previous = ReadGoldPlanAt(view,parent,parent,history,archive,policy,budget,plans);
    const auto next = ReadEmbeddedTicketPlan(coinbase,budget,SuccessorPlanTag);
    if (!previous || !next || PreviousGoldPlanParent(parent,previous->AnchorHeight()) ||
        !previous->CanStartSuccessor(*next,parent.nHeight+1,
        policy.Definition().slots.convert_to<uint64_t>())) return {};
    const auto root = ReadAuditOpeningCoinbaseCommitment(coinbase,TICKET_LANE_PLAN_TAG);
    if (!root || *root != TicketLanePlanRoot(*next,policy.Chain(),parent.GetBlockHash()) ||
        !VerifyGoldPlanApprovals(coinbase,*previous,parent.GetBlockHash(),*root,budget)) return {};
    return parent.nHeight+1;
}

} // namespace pgn::core::compact_gold_audit

