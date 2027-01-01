// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include "gold_rosette_payout.h"
#include "gold_rosette_proof_cache.h"
#include <pgn/certified_gap_memory.h>
#include <pgn/scientific_fact.h>

namespace pgn::core {
// The block verifier obtains the report root, original target, range and
// recipient from authenticated state. The wire claim supplies only evidence.
inline std::optional<GoldRosetteClaim> VerifyGoldRosetteEvidence(
    ScientificFactContext context, const EncodedCommittedGapEvidence& encoded, const CScript& recipient)
{
    if (recipient.empty() || recipient.IsUnspendable()) return {};
    const auto known = GoldRosetteProofCache::Key(context, encoded);
    if (known) {
        if (const auto verified = GoldRosetteProofCache::Instance().Find(*known))
            return GoldRosetteClaim{verified->gap_id, verified->tier, recipient};
    }
    try {
        const auto& denominator = context.policy.target_denominator;
        auto target = context.policy.target_numerator;
        if (denominator <= 0 || target <= 3 * denominator) return {};
        const auto gap = CertifiedGapMemory::Instance().Check(encoded.scientific_bytes,
            {context.proof_encoding, context.policy.scientific, context.policy.accuracy, context.policy.arithmetic});
        if (!gap) return {};
        const auto compare = [&](const Integer& threshold) {
            return compareMerit(gap->Log(), gap->Gap(), threshold, denominator, context.policy.arithmetic);
        };
        if (compare(target) != MeritDecision::Below) return {};
        for (const auto tier : {GoldRosetteTier::Silver, GoldRosetteTier::Bronze, GoldRosetteTier::Rust}) {
            target -= denominator;
            const auto decision = compare(target);
            if (decision == MeritDecision::Indeterminate) return {};
            if (decision == MeritDecision::Meets) {
                context.policy.target_numerator = target;
                const auto checked = VerifyScientificEvidence(context, encoded, *gap);
                if (!checked.evidence) return {};
                if (known) GoldRosetteProofCache::Instance().Keep(*known, {checked.evidence->Key(), tier});
                return GoldRosetteClaim{checked.evidence->Key(), tier, recipient};
            }
        }
    } catch (const std::invalid_argument&) {
        return {};
    }
    return {};
}
}
