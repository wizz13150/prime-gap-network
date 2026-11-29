// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <hash.h>
#include <pgn/issuance_budget.h>
#include <primitives/transaction.h>
#include <streams.h>

#include <algorithm>
#include <bit>
#include <optional>
#include <span>

namespace pgn::core::audit_payout_pages {

inline constexpr size_t MaximumAuthorizationBytes = 16384;

// Authenticated bounds enforce a single output per recipient across pages.
// Zero is the canonical padding node, which can only follow real recipients.
struct Node {
    CAmount total{};
    uint256 hash, first_recipient, last_recipient;

    bool Valid() const
    {
        if (total == 0) return hash.IsNull() && first_recipient.IsNull() && last_recipient.IsNull();
        return total > 0 && total <= PGN_MAX_SUPPLY_ATOMIC && !hash.IsNull() &&
               !(last_recipient < first_recipient);
    }
    SERIALIZE_METHODS(Node, obj) { READWRITE(obj.total, obj.hash, obj.first_recipient, obj.last_recipient); }
};

inline uint256 RecipientKey(const CScript& script)
{
    return (HashWriter{TaggedHash("PGN/audit-payout/recipient/3")} << script).GetHash();
}

inline uint256 OpeningCommitment(uint64_t cutoff_golds, uint64_t recipients, const uint256& payout_root,
                                 CAmount pot, uint64_t credited_slots, const uint256& credit_root)
{
    return (HashWriter{TaggedHash("PGN/audit-payout/plan/3")} << cutoff_golds << recipients <<
            payout_root << pot << credited_slots << credit_root).GetHash();
}

inline std::optional<Node> MakeLeaf(uint64_t offset, std::span<const CTxOut> outputs)
{
    if (outputs.empty()) return {};
    HashWriter writer{TaggedHash("PGN/audit-payout/page/3")};
    writer << offset;
    WriteCompactSize(writer, outputs.size());
    Node leaf;
    for (const auto& output : outputs) {
        if (output.scriptPubKey.empty() || output.scriptPubKey.IsUnspendable() ||
            output.nValue <= 0 || output.nValue > PGN_MAX_SUPPLY_ATOMIC - leaf.total) return {};
        const auto key = RecipientKey(output.scriptPubKey);
        if (!leaf.total) leaf.first_recipient = key;
        else if (!(leaf.last_recipient < key)) return {};
        leaf.last_recipient = key;
        leaf.total += output.nValue;
        writer << output;
    }
    leaf.hash = writer.GetHash();
    return leaf;
}

inline std::optional<Node> MakeParent(const Node& left, const Node& right)
{
    if (!left.Valid() || !right.Valid() || right.total > PGN_MAX_SUPPLY_ATOMIC - left.total) return {};
    if (!left.total) {
        if (right.total) return {};
        return Node{};
    }
    if (right.total && !(left.last_recipient < right.first_recipient)) return {};
    const auto hash = (HashWriter{TaggedHash("PGN/audit-payout/node/3")} << left << right).GetHash();
    return Node{left.total + right.total, hash, left.first_recipient,
                right.total ? right.last_recipient : left.last_recipient};
}

// The caller supplies the certified root and coinbase outputs. Synchronization
// needs only those outputs, the cursor and the branch carried with this Gold.
inline std::optional<CAmount> VerifyPage(const uint256& root, CAmount pot, uint64_t recipient_count,
    uint16_t page_outputs, uint64_t offset, std::span<const CTxOut> outputs, std::span<const Node> branch)
{
    if (pot <= 0 || pot > PGN_MAX_SUPPLY_ATOMIC || !page_outputs || offset >= recipient_count ||
        offset % page_outputs || outputs.size() != std::min<uint64_t>(page_outputs, recipient_count - offset)) return {};
    const uint64_t last_page = (recipient_count - 1) / page_outputs;
    if (branch.size() != static_cast<size_t>(std::bit_width(last_page))) return {};
    auto node = MakeLeaf(offset, outputs);
    if (!node) return {};
    const CAmount page_total = node->total;
    uint64_t index = offset / page_outputs;
    for (size_t level = 0; node && level < branch.size(); ++level, index >>= 1) {
        const auto& sibling = branch[level];
        if (((index ^ 1) <= (last_page >> level)) != (sibling.total > 0)) return {};
        node = index & 1 ? MakeParent(sibling, *node) : MakeParent(*node, sibling);
    }
    if (!node || node->hash != root || node->total != pot) return {};
    return page_total;
}

struct VerifiedPages {
    size_t outputs{};
    CAmount paid{};
};

// Payments immediately follow the winner's output. Each proof starts at the
// cursor advanced by the preceding page, and all pages must verify before
// the caller changes the issuance state.
inline std::optional<VerifiedPages> ReadPaymentPages(DataStream& wire, const uint256& root,
    CAmount pot, uint64_t recipient_count, uint16_t page_outputs, uint64_t offset,
    std::span<const CTxOut> payments)
{
    if (!page_outputs || offset >= recipient_count || offset % page_outputs) return {};
    const auto pages = ReadCompactSize(wire);
    const auto remaining_pages = 1 + (recipient_count - offset - 1) / page_outputs;
    if (!pages || pages > remaining_pages || pages > payments.size()) return {};
    const auto branch_depth = std::bit_width((recipient_count - 1) / page_outputs);
    std::vector<Node> branch(branch_depth);
    VerifiedPages accepted;
    for (uint64_t i = 0; i < pages; ++i) {
        const auto count = ReadCompactSize(wire);
        if (count != std::min<uint64_t>(page_outputs, recipient_count - offset) ||
            count > payments.size() - accepted.outputs) return {};
        for (auto& sibling : branch) wire >> sibling;
        const auto paid = VerifyPage(root, pot, recipient_count, page_outputs, offset,
                                     payments.subspan(accepted.outputs, count), branch);
        if (!paid || *paid > pot - accepted.paid) return {};
        accepted.paid += *paid;
        accepted.outputs += count;
        offset += count;
    }
    return accepted;
}

} // namespace pgn::core::audit_payout_pages
