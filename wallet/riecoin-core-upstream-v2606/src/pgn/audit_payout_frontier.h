// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <pgn/audit_payout_pages.h>
#include <limits>

namespace pgn::core::audit_payout_pages {

// The proof opens an interval of the existing payout tree. Siblings outside
// the interval are read once, from left to right. The caller supplies the
// next unpaid output and advances it only after the entire plan verifies.
inline std::optional<VerifiedPages> ReadPaymentFrontier(DataStream& wire, const uint256& root,
    CAmount pot, uint64_t recipient_count, uint16_t page_outputs, uint64_t offset,
    std::span<const CTxOut> payments)
{
    if (pot <= 0 || pot > PGN_MAX_SUPPLY_ATOMIC || !page_outputs ||
        offset >= recipient_count || offset % page_outputs) return {};

    const uint64_t last_page = (recipient_count - 1) / page_outputs;
    const uint64_t first = offset / page_outputs;
    const auto count = ReadCompactSize(wire);
    if (!count || count - 1 > last_page - first) return {};
    const uint64_t last = first + count - 1;
    const uint64_t output_count = last == last_page ? recipient_count - offset : count * page_outputs;
    if (output_count > payments.size()) return {};

    const unsigned depth = std::bit_width(last_page);
    auto siblings = ReadCompactSize(wire);
    if (siblings > 2 * depth) return {};

    VerifiedPages accepted;
    const auto visit = [&](const auto& subtree, uint64_t low, uint64_t high) -> std::optional<Node> {
        if (high < first || low > last) {
            if (!siblings) return {};
            --siblings;
            Node sibling;
            wire >> sibling;
            if (!sibling.Valid() || (sibling.total > 0) != (low <= last_page)) return {};
            return sibling;
        }
        if (low == high) {
            const auto leaf_offset = low * page_outputs;
            const auto leaf_count = std::min<uint64_t>(page_outputs, recipient_count - leaf_offset);
            const auto leaf = MakeLeaf(leaf_offset, payments.subspan(accepted.outputs, leaf_count));
            if (!leaf || leaf->total > pot - accepted.paid) return {};
            accepted.outputs += leaf_count;
            accepted.paid += leaf->total;
            return leaf;
        }
        const uint64_t middle = low + (high - low) / 2;
        const auto left = subtree(subtree, low, middle);
        if (!left) return {};
        const auto right = subtree(subtree, middle + 1, high);
        if (!right) return {};
        return MakeParent(*left, *right);
    };

    const uint64_t tree_end = depth
        ? std::numeric_limits<uint64_t>::max() >> (std::numeric_limits<uint64_t>::digits - depth) : 0;
    const auto node = visit(visit, 0, tree_end);
    if (!node || siblings || accepted.outputs != output_count || node->hash != root || node->total != pot) return {};
    return accepted;
}

} // namespace pgn::core::audit_payout_pages
