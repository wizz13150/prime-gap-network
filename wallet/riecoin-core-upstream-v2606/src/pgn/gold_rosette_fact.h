// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include "gold_rosette_payout.h"
#include <hash.h>
#include <pgn/fact_history.h>

namespace pgn::core {
struct VerifiedGoldRosetteClaim {
    uint256 request;
    GoldRosetteClaim claim;
};

inline uint256 GoldRosetteFactKey(const uint256& chain, const uint256& mathematical_gap)
{
    HashWriter key{TaggedHash("PGN/GOLD/ROSETTE-CLAIM/1")};
    key << chain << mathematical_gap;
    return key.GetHash();
}

inline uint256 GoldRosetteCohortKey(const FactHead& head)
{
    HashWriter key{TaggedHash("PGN/GOLD/ROSETTE-COHORT/1")};
    key << head.chain << head.tip;
    return key.GetHash();
}

inline FactClaim GoldRosetteCohortCommitment(const FactHead& head, std::span<const VerifiedGoldRosetteClaim> claims)
{
    HashWriter root{TaggedHash("PGN/GOLD/ROSETTE-COHORT-COMMITMENT/1")};
    root << head.chain << head.tip << static_cast<uint64_t>(claims.size());
    for (const auto& item : claims) {
        root << item.request << item.claim.gap_id << static_cast<uint8_t>(item.claim.tier) << item.claim.recipient;
    }
    return {root.GetHash(), head.tip};
}

inline bool MatchesGoldRosetteCohort(const FactHead& head, std::span<const VerifiedGoldRosetteClaim> claims,
                                     const std::optional<FactClaim>& committed)
{
    if (!head.Valid()) return false;
    if (claims.empty()) return !committed;
    return committed == GoldRosetteCohortCommitment(head, claims);
}

// Append to the block's existing fact step so native Connect/Disconnect can
// apply or rewind every claim together with the rest of the Gold block.
template <typename HasFact>
bool AppendGoldRosetteFacts(FactHistoryStep& step, std::span<const VerifiedGoldRosetteClaim> claims,
                            HasFact&& has_fact_on_parent)
{
    if (step.direction != FactDirection::Forward || !step.Valid()) return false;
    if (claims.empty()) return true;
    auto candidate = step;
    const auto& head = candidate.forward.after;
    auto& changes = candidate.forward.changes;
    const auto cohort_key = GoldRosetteCohortKey(head);
    if (has_fact_on_parent(cohort_key)) return false;
    changes.push_back({cohort_key, {}, GoldRosetteCohortCommitment(head, claims)});
    for (const auto& item : claims) {
        if (item.request.IsNull() || item.claim.gap_id.IsNull()) return false;
        const auto key = GoldRosetteFactKey(head.chain, item.claim.gap_id);
        if (has_fact_on_parent(key)) return false;
        changes.push_back({key, {}, FactClaim{item.request, head.tip}});
    }
    std::ranges::sort(changes, [](const FactChange& left, const FactChange& right) {
        return left.fact < right.fact;
    });
    if (!candidate.Valid()) return false;
    step = std::move(candidate);
    return true;
}
}
