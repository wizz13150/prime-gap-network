// Verify the authorized audit payout directly from a Gold block.
#pragma once

#include <hash.h>
#include <logging.h>
#include <pgn/audit_payout_frontier.h>
#include <pgn/gold_chain_rules.h>
#include <pgn/native_audit_settlement.h>
#include <pgn/native_compact_gold_genesis.h>
#include <pgn/gold_testnet_scope.h>

namespace pgn::core::certified_audit_settlement {
namespace gold = compact_gold_audit;
using Bytes = std::vector<unsigned char>;
inline constexpr std::string_view Tag{"PGN-AUDIT-PAYOUT-FIXTURE-1"};
inline constexpr std::string_view ExplicitCutoffTag{"PGN-AUDIT-PAYOUT-FIXTURE-2"};
inline constexpr std::string_view PagedTag{"PGN-AUDIT-PAYOUT-PAGE-3"};
inline constexpr std::string_view FrontierTag{"PGN-AUDIT-PAYOUT-FRONTIER-4"};

inline uint256 Commitment(uint64_t gold_count, const std::vector<CTxOut>& payments)
{
    HashWriter writer{TaggedHash("PGN/audit-payout/fixture/grouped/1")};
    return (writer << gold_count << payments).GetHash();
}

inline bool UsesCertifiedSettlement(const ChainMonetaryPolicy& policy, const CBlockIndex& parent)
{
    // Ledger audit pay: no page is signed. Every node recomputes the pay of a period from the audits
    // the Gold blocks carry (PrepareNativeAuditSettlement), so it is paid whoever is online.
    if (GoldChainRulesFor(policy.Chain()).ledger_audit_pay) return false;
    if (UsesGoldTestnet(policy.Chain())) return true;
    static const auto genesis = uint256::FromHex("7c588b74c90e113ed32fcbe2f0ad9407e3b1d90ebe67b421cce2b35c2948e21f");
    return genesis && policy.Chain() == *genesis && parent.nHeight >= 10;
}

inline bool CheckApproval(DataStream& votes, const CCoinsView& view, const CBlockIndex& parent,
    const ChainMonetaryPolicy& policy, const NativeAuditSettlementContext& context, const uint256& commitment)
{
    const auto range = ReadChainRangePolicy(view, parent, context.history, context.schedule.archive, context.policy);
    if (!range.policy) return false;
    gold::GoldPlanCache cache;
    const auto* plan = gold::ReadGoldPlanAt(view, parent, parent, context.history, context.schedule.archive,
                                          *range.policy, context.signature, cache);
    if (!plan) return false;
    const auto& actors = plan->Actors();
    const ScriptWorkContext signing{policy.Chain(), commitment, parent.GetBlockHash()};
    auto count = ReadCompactSize(votes);
    if (count <= actors.size() * 2 / 3 || count > actors.size()) return false;
    size_t next = 0;
    while (count--) {
        const auto index = ReadCompactSize(votes);
        if (index < next || index >= actors.size()) return false;
        const auto signature = gold::wire_detail::ReadBytes(votes, context.signature.signature_bytes);
        if (!VerifyScriptWork(signing, actors[index], signature, context.signature).proof) return false;
        next = index + 1;
    }
    return votes.empty();
}

inline bool SpendAuditReserve(IssuanceSnapshot& after, CAmount payment)
{
    if (payment <= 0 || payment > after.pools->audit) return false;
    const auto total = IssuanceBudgetState::Create(after.cap, after.minted, after.promised);
    auto& partition = *after.partition;
    const auto ordinary = IssuanceBudgetState::Create(partition.ordinary_cap, partition.ordinary_minted, partition.ordinary_promised);
    if (!total || !ordinary) return false;
    const auto paid_total = total->MintReserved(payment);
    const auto paid_ordinary = ordinary->MintReserved(payment);
    auto& settlement = *after.audit_settlement;
    if (!paid_total || !paid_ordinary || payment > PGN_MAX_SUPPLY_ATOMIC - settlement.total_paid) return false;
    after.minted = paid_total->CumulativeMinted();
    after.promised = paid_total->Promised();
    partition.ordinary_minted = paid_ordinary->CumulativeMinted();
    partition.ordinary_promised = paid_ordinary->Promised();
    after.pools->audit -= payment;
    settlement.total_paid += payment;
    return true;
}

inline std::optional<AuditSettlementPage> PreparePaged(DataStream& wire, const CCoinsView& view,
    const CBlockIndex& parent, const ChainMonetaryPolicy& policy, const NativeAuditSettlementContext& context,
    const IssuanceSnapshot& before, std::span<const CTxOut> outputs, IssuanceSnapshot& after, bool frontier)
{
    if (!UsesGoldTestnet(policy.Chain())) return {};
    auto next = after;
    auto& state = *next.audit_settlement;
    const bool opening = !state.active;
    AuditSettlementActive cursor;
    uint64_t credited_slots{};
    uint256 credit_root;
    if (opening) {
        wire >> cursor.golds;
        cursor.tasks = ReadCompactSize(wire, false);
        wire >> cursor.root;
        wire >> credited_slots >> credit_root;
        cursor.height = parent.nHeight;
        cursor.cutoff = parent.GetBlockHash();
        if (!cursor.tasks || cursor.root.IsNull() || credited_slots < cursor.tasks || credit_root.IsNull() ||
            !cursor.golds || cursor.golds > before.epochs->golds ||
            cursor.golds % policy.Epochs()->audit_period || cursor.golds <= state.completed_golds ||
            cursor.height <= state.completed_height) return {};
        const auto reserved = QuoteCumulativeAuditAccrual(*policy.Epochs(), cursor.golds);
        if (!reserved || *reserved <= state.total_paid || *reserved - state.total_paid > next.pools->audit) return {};
        cursor.pot = cursor.grouped_remaining = *reserved - state.total_paid;
        if (cursor.tasks > static_cast<uint64_t>(cursor.pot)) return {};
    } else {
        cursor = *state.active;
        const auto* anchor = parent.GetAncestor(cursor.height);
        if (!anchor || anchor->GetBlockHash() != cursor.cutoff) return {};
    }
    if (!cursor.Valid() || outputs.size() < 2) return {};
    const auto first = cursor.next;
    const auto read_pages = frontier ? audit_payout_pages::ReadPaymentFrontier : audit_payout_pages::ReadPaymentPages;
    const auto pages = read_pages(wire, cursor.root, cursor.pot, cursor.tasks,
        policy.Audits()->page_outputs, first, outputs.subspan(1));
    if (!pages || pages->paid > cursor.grouped_remaining) return {};
    if (opening) {
        const auto commitment = audit_payout_pages::OpeningCommitment(cursor.golds, cursor.tasks, cursor.root,
                                                                       cursor.pot, credited_slots, credit_root);
        if (!CheckApproval(wire, view, parent, policy, context, commitment)) return {};
    } else if (!wire.empty()) return {};
    if (!SpendAuditReserve(next, pages->paid)) return {};
    cursor.next += pages->outputs;
    cursor.grouped_remaining -= pages->paid;
    if (cursor.next == cursor.tasks) {
        if (cursor.grouped_remaining) return {};
        state.completed_golds = cursor.golds;
        state.completed_height = cursor.height;
        state.active.reset();
    } else {
        if (!cursor.grouped_remaining) return {};
        state.active = cursor;
    }
    if (!next.Valid()) return {};
    after = std::move(next);
    AuditSettlementPage page;
    page.first = first;
    page.count = pages->outputs;
    page.paid = pages->paid;
    const auto payments = outputs.subspan(1, pages->outputs);
    page.outputs.assign(payments.begin(), payments.end());
    return page;
}

inline std::optional<AuditSettlementPage> Prepare(const CCoinsView& view, const CBlockIndex& parent, const CBlock& block,
    const ChainMonetaryPolicy& policy, const NativeAuditSettlementContext* context, IssuanceSnapshot& after)
{
    if (!UsesCertifiedSettlement(policy, parent)) return PrepareNativeAuditSettlement(view, parent, policy, context, after);
    if (!context || !policy.Audits() || !policy.Audits()->grouped || !policy.Epochs() ||
        !after.audit_settlement || !after.audit_settlement->grouped ||
        !after.pools || !after.partition || block.vtx.empty() || !block.vtx.front()->IsCoinBase()) return {};

    std::optional<Bytes> authorization;
    bool explicit_cutoff{};
    bool paged{};
    bool frontier{};
    std::vector<CTxOut> outputs;
    for (const auto& output : block.vtx.front()->vout) {
        if (output.nValue > 0) outputs.push_back(output);
        CScript::const_iterator cursor;
        opcodetype opcode;
        const bool is_frontier = gold::wire_detail::IsTag(output.scriptPubKey, cursor, opcode, FrontierTag);
        const bool is_page = is_frontier || gold::wire_detail::IsTag(output.scriptPubKey, cursor, opcode, PagedTag);
        const bool tagged = !is_page && gold::wire_detail::IsTag(output.scriptPubKey, cursor, opcode, ExplicitCutoffTag);
        if (!is_page && !tagged && !gold::wire_detail::IsTag(output.scriptPubKey, cursor, opcode, Tag)) continue;
        if (!is_page && !tagged && parent.nHeight != 10) return {};
        Bytes bytes;
        const auto tag = is_frontier ? FrontierTag : is_page ? PagedTag : tagged ? ExplicitCutoffTag : Tag;
        const auto tag_size = tag.size();
        if (authorization || output.nValue != 0 || opcode != tag_size ||
            !output.scriptPubKey.GetOp(cursor, opcode, bytes) || cursor != output.scriptPubKey.end() ||
            !CheckMinimalPush(bytes, opcode) || bytes.empty() ||
            bytes.size() > audit_payout_pages::MaximumAuthorizationBytes) return {};
        authorization = std::move(bytes);
        explicit_cutoff = tagged;
        paged = is_page;
        frontier = is_frontier;
    }
    // The normal coinbase check below still enforces the exact winner and fees.
    // An omitted settlement leaves the reserve intact and does not read audits.
    if (!authorization) return AuditSettlementPage{};
    const auto before = view.GetPgnIssuanceState();
    if (!before || !before->epochs || before->epochs->last_gold_height != parent.nHeight ||
        !before->audit_settlement || !policy.Epochs()->audit_period) return {};
    DataStream votes{std::span<const uint8_t>{*authorization}};
    if (paged) {
        try {
            return PreparePaged(votes, view, parent, policy, *context, *before, outputs, after, frontier);
        } catch (const std::ios_base::failure&) {
            return {};
        }
    }
    if (after.audit_settlement->active) return {};
    uint64_t cutoff_golds = before->epochs->golds;
    if (outputs.size() < 2) return {};
    size_t payment_count = outputs.size() - 1;
    if (explicit_cutoff) {
        try {
            votes >> cutoff_golds;
            payment_count = ReadCompactSize(votes);
        } catch (const std::ios_base::failure&) {
            return {};
        }
    }
    if (!payment_count || payment_count > policy.Audits()->page_outputs || payment_count >= outputs.size()) return {};
    // The native coinbase verifier checks the full ordered sequence, including
    // winner and rosette outputs outside this certified payout page.
    std::vector<CTxOut> payments(outputs.begin() + 1, outputs.begin() + 1 + payment_count);
    auto& state = *after.audit_settlement;
    if (!cutoff_golds || cutoff_golds > before->epochs->golds || cutoff_golds % policy.Epochs()->audit_period ||
        cutoff_golds <= state.completed_golds || parent.nHeight <= state.completed_height) return {};
    const auto reserved = QuoteCumulativeAuditAccrual(*policy.Epochs(), cutoff_golds);
    if (!reserved || *reserved < state.total_paid) return {};
    const CAmount pot = *reserved - state.total_paid;
    if (pot <= 0 || pot > after.pools->audit) return {};
    CAmount sum = 0;
    for (const auto& output : payments) {
        if (output.scriptPubKey.empty() || output.scriptPubKey.IsUnspendable() || output.nValue > pot - sum) return {};
        sum += output.nValue;
    }
    if (sum != pot) return {};

    try {
        if (!CheckApproval(votes, view, parent, policy, *context, Commitment(cutoff_golds, payments))) return {};
    } catch (const std::ios_base::failure&) {
        return {};
    }

    if (!SpendAuditReserve(after, pot)) return {};
    state.completed_golds = cutoff_golds;
    state.completed_height = parent.nHeight;
    if (!after.Valid()) return {};
    AuditSettlementPage page;
    page.count = payments.size();
    page.paid = pot;
    page.outputs = std::move(payments);
    LogInfo("Audit settlement verified for cutoff %s from Gold plan, no audit history lookup", parent.GetBlockHash().GetHex());
    return page;
}
} // namespace pgn::core::certified_audit_settlement
