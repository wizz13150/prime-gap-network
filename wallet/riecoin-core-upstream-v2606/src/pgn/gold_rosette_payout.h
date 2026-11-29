// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <pgn/gold_epoch_policy.h>
#include <script/script.h>
#include <uint256.h>

#include <array>
#include <map>

namespace pgn::core {
enum class GoldRosetteTier : uint8_t {Silver, Bronze, Rust};

struct GoldRosetteClaim {
    uint256 gap_id;
    GoldRosetteTier tier;
    CScript recipient;
};

struct GoldRosettePayout {
    std::array<CAmount, 3> carried{};
    std::map<CScript, CAmount> payments;
    CAmount paid{};
};

// The caller authenticates the claims and fixes their membership before the
// payout block. The three balances include this Gold block's allocations.
inline std::optional<GoldRosettePayout> QuoteGoldRosettePayout(
    std::array<CAmount, 3> balances, std::span<const GoldRosetteClaim> claims)
{
    CAmount total{};
    for (const auto amount : balances) {
        if (amount < 0 || amount > PGN_MAX_SUPPLY_ATOMIC - total) return {};
        total += amount;
    }

    std::vector<const GoldRosetteClaim*> ordered;
    ordered.reserve(claims.size());
    std::array<uint64_t, 3> counts{};
    for (const auto& claim : claims) {
        const auto tier = size_t(claim.tier);
        if (tier >= counts.size() || claim.gap_id.IsNull() || claim.recipient.empty()
            || claim.recipient.IsUnspendable()) return {};
        ++counts[tier];
        ordered.push_back(&claim);
    }
    std::sort(ordered.begin(), ordered.end(), [](const auto* a, const auto* b) {
        return a->gap_id < b->gap_id;
    });
    if (std::adjacent_find(ordered.begin(), ordered.end(), [](const auto* a, const auto* b) {
        return a->gap_id == b->gap_id;
    }) != ordered.end()) return {};

    GoldRosettePayout result;
    for (size_t tier = 0; tier < balances.size(); ++tier) {
        if (!counts[tier]) result.carried[tier] = balances[tier];
    }
    std::array<uint64_t, 3> ordinal{};
    for (const auto* claim : ordered) {
        const auto tier = size_t(claim->tier);
        const auto share = QuoteAuditPotRange(balances[tier], counts[tier], ordinal[tier]++, 1);
        if (!share) return {};
        if (*share) {
            result.payments[claim->recipient] += *share;
            result.paid += *share;
        }
    }
    return result;
}
}
