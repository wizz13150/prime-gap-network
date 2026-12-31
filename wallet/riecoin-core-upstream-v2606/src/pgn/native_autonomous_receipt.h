// MIT. A report and its two answers, independently verifiable after the beacon.
#pragma once

#include "native_autonomous_deposits.h"
#include "native_compact_gold_early_wire.h"
#include <pubkey.h>

namespace pgn::core::compact_gold_audit::kzg_preview {

inline constexpr std::string_view AutonomousReceiptTag{"PGN-A2-RECEIPT-1"};
static_assert(SlotCount == 2 && SamplesPerSlot == 4);
using AutonomousSlotProofs = std::array<uint8_t, 64 * SamplesPerSlot>;
using AutonomousProofs = std::array<AutonomousSlotProofs, SlotCount>;

struct CompactEarlyReceipt {
    EarlyAuditReceipt terms;
    CScript sampled_counts;
    // A2 uses terms.opening for the authenticated public points. Only the
    // historical formats carry sampled_counts, nonce and pledge.
    std::optional<AutonomousProofs> autonomous{};
};

inline bool IsAutonomousReceipt(std::span<const uint8_t> encoded)
{
    return encoded.size() >= AutonomousReceiptTag.size() &&
        std::ranges::equal(encoded.first(AutonomousReceiptTag.size()), AutonomousReceiptTag);
}

inline bool AutonomousReceiptShape(const CompactEarlyReceipt& receipt, ScriptWorkBudget budget)
{
    const auto& terms = receipt.terms;
    const auto script_ok = [&](const CScript& script) {
        return !script.empty() && script.size() <= budget.script_bytes && !script.IsUnspendable();
    };
    if (!receipt.autonomous || !receipt.sampled_counts.empty() || !terms.nonce.IsNull() || !terms.pledge.empty() ||
        !terms.report.lease || !terms.report.lease->epoch || terms.report.round != 0 ||
        terms.report.lease->epoch->ordinal != terms.report.range || terms.report.lease->issuer != terms.report.owner ||
        !ValidGoldClaimShape(terms.report, budget) || terms.challenge_anchor.IsNull() ||
        !script_ok(terms.challenger) || terms.challenger == terms.report.owner ||
        terms.opening.empty() || terms.opening.size() > MaximumFrontier) return false;
    for (size_t slot = 0; slot < SlotCount; ++slot) {
        if (!script_ok(terms.auditors[slot]) || terms.auditors[slot] == terms.challenger ||
            terms.answers[slot].empty() || terms.answers[slot].size() > budget.signature_bytes) return false;
    }
    return true;
}

inline std::optional<Bytes> EncodeAutonomousReceipt(const CompactEarlyReceipt& receipt, WireBudget limits)
{
    limits = AutonomousClaimBudget(limits);
    if (!AutonomousReceiptShape(receipt, limits.scripts)) return {};
    const auto& terms = receipt.terms;
    const auto claim = BuildGoldClaimScript(terms.report, limits);
    if (!claim || claim->size() > AutonomousClaimScriptBytes) return {};
    DataStream stream;
    for (uint8_t byte : AutonomousReceiptTag) stream << byte;
    stream << *claim << terms.challenge_anchor << terms.challenger << terms.opening;
    for (size_t slot = 0; slot < SlotCount; ++slot) {
        stream << terms.auditors[slot] << (*receipt.autonomous)[slot] << terms.answers[slot];
    }
    if (stream.size() > limits.payload_bytes) return {};
    const auto* first = reinterpret_cast<const uint8_t*>(stream.data());
    return Bytes{first, first + stream.size()};
}

inline std::optional<CompactEarlyReceipt> DecodeAutonomousReceipt(std::span<const uint8_t> wire, WireBudget limits)
{
    if (wire.size() > limits.payload_bytes || !IsAutonomousReceipt(wire)) return {};
    limits = AutonomousClaimBudget(limits);
    try {
        DataStream stream{std::as_bytes(wire.subspan(AutonomousReceiptTag.size()))};
        auto report = ReadAutonomousClaim(wire_detail::ReadScript(stream, AutonomousClaimScriptBytes), limits);
        if (!report) return {};
        CompactEarlyReceipt receipt;
        auto& terms = receipt.terms;
        terms.report = std::move(*report);
        stream >> terms.challenge_anchor;
        terms.challenger = wire_detail::ReadScript(stream, limits.scripts.script_bytes);
        terms.opening = wire_detail::ReadHashes(stream, MaximumFrontier);
        auto& proofs = receipt.autonomous.emplace();
        for (size_t slot = 0; slot < SlotCount; ++slot) {
            terms.auditors[slot] = wire_detail::ReadScript(stream, limits.scripts.script_bytes);
            stream >> proofs[slot];
            terms.answers[slot] = wire_detail::ReadBytes(stream, limits.scripts.signature_bytes);
        }
        if (stream.empty() && AutonomousReceiptShape(receipt, limits.scripts)) return receipt;
    } catch (const std::ios_base::failure&) {}
    return {};
}

// The same beacon draw is used during admission and accepted-history projection.
inline VerifiedEarlyReceiptProof AutonomousSample(const uint256& chain, const EarlyAuditReceipt& terms,
                                                 const Hash& identity)
{
    const auto seed = GoldOpenAuditSeed(chain, terms.challenge_anchor, terms.report.request, uint256{identity});
    const auto sample = NativeAuditPartitions<SamplesPerSlot>(uint256{terms.report.proof.count_root}, seed);
    Partitions indices{};
    for (size_t slot = 0; slot < SlotCount; ++slot) std::ranges::copy(sample[slot], indices[slot].begin());
    return {seed, indices};
}

inline Hash AutonomousAnswerScope(const Hash& owned_leaf, const uint256& beacon, const CScript& challenger,
    const CScript& actor, uint8_t slot, const std::array<uint8_t, SamplesPerSlot>& indices)
{
    // Raw hashes and CompactSize-prefixed scripts, followed by five single bytes.
    auto writer = detail::Domain("PGN/A2/SCOPE/2");
    detail::Put(writer, owned_leaf);
    detail::Put(writer, ToHash(beacon));
    DataStream scripts;
    scripts << challenger << actor;
    writer.Write(reinterpret_cast<const uint8_t*>(scripts.data()), scripts.size());
    writer.Write(&slot, 1);
    writer.Write(indices.data(), indices.size());
    return detail::Final(writer);
}

inline Hash AutonomousCentileChallenge(const Hash& scope, uint8_t index)
{
    auto writer = detail::Domain("PGN/A2/PROVE/2");
    detail::Put(writer, scope);
    writer.Write(&index, 1);
    return detail::Final(writer);
}

inline Hash AutonomousAnswerDigest(const Hash& scope, const AutonomousSlotProofs& proofs)
{
    auto writer = detail::Domain("PGN/A2/ANSWER/2");
    detail::Put(writer, scope);
    writer.Write(proofs.data(), proofs.size());
    return detail::Final(writer);
}

// The answers whose four sampled points signed. The digest covers the scope and the four signatures; the points follow.
inline CheckedProofs& SignedAutonomousAnswers()
{
    static CheckedProofs answers;
    return answers;
}

inline Hash AutonomousAnswerKey(const Hash& digest, std::span<const Hash> points)
{
    auto writer = detail::Domain("PGN/A2/ANSWER-CHECKED/1");
    detail::Put(writer, digest);
    for (const auto& point : points) detail::Put(writer, point);
    return detail::Final(writer);
}

// The caller authenticates the report and the draw on the exact branch.
// Each sampled point verifies possession of its own witness for this answer.
inline bool VerifyAutonomousSampleAnswers(const uint256& chain, const Hash& identity,
    const CompactEarlyReceipt& receipt, const Partitions& indices, ScriptWorkBudget budget)
{
    if (!AutonomousReceiptShape(receipt, budget)) return false;
    const auto& terms = receipt.terms;
    const auto keys = VerifyOpening(terms.report.proof.count_root, indices, terms.opening);
    if (!keys) return false;
    const auto owned = ReportOwnedLeaf(identity, terms.report.owner);
    for (size_t slot = 0; slot < SlotCount; ++slot) {
        const auto& actor = terms.auditors[slot];
        const auto& proofs = (*receipt.autonomous)[slot];
        const auto scope = AutonomousAnswerScope(owned, terms.challenge_anchor, terms.challenger, actor,
                                                 static_cast<uint8_t>(slot), indices[slot]);
        const auto digest = AutonomousAnswerDigest(scope, proofs);
        if (!VerifyScriptWork({chain, uint256{digest}, terms.challenge_anchor}, actor, terms.answers[slot],
                              budget).proof) return false;
        const auto checked = AutonomousAnswerKey(digest, (*keys)[slot]);
        if (SignedAutonomousAnswers().Known(checked)) continue;
        for (size_t pos = 0; pos < SamplesPerSlot; ++pos) {
            const auto challenge = AutonomousCentileChallenge(scope, indices[slot][pos]);
            const XOnlyPubKey key{(*keys)[slot][pos]};
            if (!key.VerifySchnorr(uint256{challenge}, std::span{proofs}.subspan(pos * 64, 64))) return false;
        }
        SignedAutonomousAnswers().Keep(checked);
    }
    return true;
}

} // namespace pgn::core::compact_gold_audit::kzg_preview
