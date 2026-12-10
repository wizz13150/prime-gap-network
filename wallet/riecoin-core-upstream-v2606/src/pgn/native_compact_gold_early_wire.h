// MIT. Canonical fields needed to verify a pre-Gold audit, without its dialogue.
#pragma once

#include "native_compact_gold_claim.h"
#include "native_compact_gold_early_quote.h"
#include "native_gold_open_audit.h"

namespace pgn::core::compact_gold_audit {

struct EarlyAuditReceipt {
    GoldClaim report;
    uint256 challenge_anchor;
    CScript challenger;
    uint256 nonce;
    Bytes pledge;
    Frontier opening;
    std::array<CScript,SlotCount> auditors;
    std::array<Bytes,SlotCount> answers;
};

inline bool EarlyAuditReceiptShape(const EarlyAuditReceipt& receipt, ScriptWorkBudget budget)
{
    const auto script_ok = [&](const CScript& script) {
        return !script.empty() && !script.IsUnspendable() && script.size() <= budget.script_bytes;
    };
    const auto signature_ok = [&](const Bytes& signature) {
        return !signature.empty() && signature.size() <= budget.signature_bytes;
    };
    // The report's place in its block's report batch: empty for the block's own Gold. Only a chain that
    // audits every report accepts another place (EarlyAuditMatchesPlan, ReadOpenReportAudit).
    const auto& place = receipt.report.proof;
    return ValidGoldClaimShape(receipt.report,budget) &&
        place.report_path.size() <= MaximumReportPath &&
        place.report_index < (uint32_t{1} << place.report_path.size()) &&
        !receipt.challenge_anchor.IsNull() && !receipt.nonce.IsNull() &&
        script_ok(receipt.challenger) && receipt.challenger != receipt.report.owner &&
        signature_ok(receipt.pledge) && !receipt.opening.empty() && receipt.opening.size() <= TreeWidth &&
        std::ranges::all_of(receipt.auditors,script_ok) && std::ranges::all_of(receipt.answers,signature_ok);
}

inline std::optional<Bytes> EncodeEarlyAuditReceipt(const EarlyAuditReceipt& receipt, WireBudget budget)
{
    if (!EarlyAuditReceiptShape(receipt,budget.scripts)) return {};
    const auto& report = receipt.report;
    // This form has no place in a batch: only the compact form carries one (PGN-EARLY-COUNT-2).
    if (report.proof.report_index != 0 || !report.proof.report_path.empty()) return {};
    DataStream stream;
    stream << report.request << report.range << report.round << report.owner;
    stream << report.proof.count_root << report.proof.scientific_root << report.proof.owner_signature;
    stream << receipt.challenge_anchor << receipt.challenger << receipt.nonce << receipt.pledge << receipt.opening;
    for (size_t slot = 0; slot < SlotCount; ++slot) stream << receipt.auditors[slot] << receipt.answers[slot];
    if (report.lease) WriteGoldClaimLease(stream,*report.lease);
    if (stream.size() > budget.payload_bytes) return {};
    const auto* first = reinterpret_cast<const uint8_t*>(stream.data());
    return Bytes{first,first+stream.size()};
}

inline uint256 GoldAuditWitnessReservation(const Bytes& payload)
{
    return (HashWriter{TaggedHash("PGN/GOLD/AUDIT-WITNESS/1")} << payload).GetHash();
}

inline std::optional<EarlyAuditReceipt> DecodeEarlyAuditReceipt(std::span<const uint8_t> bytes, WireBudget budget)
{
    if (bytes.empty() || bytes.size() > budget.payload_bytes) return {};
    try {
        DataStream stream{std::as_bytes(bytes)};
        EarlyAuditReceipt receipt;
        auto& report = receipt.report;
        stream >> report.request >> report.range >> report.round;
        report.owner = wire_detail::ReadScript(stream,budget.scripts.script_bytes);
        stream >> report.proof.count_root >> report.proof.scientific_root;
        report.proof.owner_signature = wire_detail::ReadBytes(stream,budget.scripts.signature_bytes);
        stream >> receipt.challenge_anchor;
        receipt.challenger = wire_detail::ReadScript(stream,budget.scripts.script_bytes);
        stream >> receipt.nonce;
        receipt.pledge = wire_detail::ReadBytes(stream,budget.scripts.signature_bytes);
        receipt.opening = wire_detail::ReadHashes(stream,TreeWidth);
        for (size_t slot = 0; slot < SlotCount; ++slot) {
            receipt.auditors[slot] = wire_detail::ReadScript(stream,budget.scripts.script_bytes);
            receipt.answers[slot] = wire_detail::ReadBytes(stream,budget.scripts.signature_bytes);
        }
        if (!stream.empty()) report.lease = ReadGoldClaimLease(stream,budget.scripts);
        if (!stream.empty() || !EarlyAuditReceiptShape(receipt,budget.scripts)) return {};
        return receipt;
    } catch (const std::ios_base::failure&) {
        return {};
    }
}

struct VerifiedEarlyReceiptProof {
    uint256 seed;
    Partitions indices;
};

// The caller checks lane membership and independent challenge authority on the
// accepted branch. This checks the evidence without any of the relay state.
inline std::optional<VerifiedEarlyReceiptProof> VerifyEarlyReceiptProof(const uint256& chain,
    const EarlyAuditReceipt& receipt,ScriptWorkBudget budget)
{
    if (!EarlyAuditReceiptShape(receipt,budget)) return {};
    const auto& report = receipt.report;
    const ReportScope report_scope{ToHash(chain),ToHash(report.request)};
    const auto identity = ReportIdentity(report_scope,report.proof.count_root,report.proof.scientific_root);
    const EarlyAuditScope challenge{chain,receipt.challenge_anchor,report.request,report.owner,receipt.challenger};
    const auto quoted = VerifyEarlyAuditQuote(challenge,receipt.nonce,uint256{identity},
                                           receipt.pledge,report.proof.owner_signature,budget);
    if (!quoted) return {};
    const auto seed = std::optional{GoldAuditSampleSeed(GoldChainRulesFor(chain),*quoted,chain,
        receipt.challenge_anchor,report.request,uint256{identity})};
    const auto samples = NativeAuditPartitions<GoldAuditCentiles>(uint256{report.proof.count_root},*seed);
    Partitions indices{};
    for (size_t slot = 0; slot < SlotCount; ++slot) {
        std::ranges::copy(samples[slot],indices[slot].begin());
    }
    const auto leaves = VerifyOpening(report.proof.count_root,indices,receipt.opening);
    const SignedAuditScope answer_scope{report_scope,ToHash(receipt.challenge_anchor),ToHash(*seed),
        report.proof.count_root,report.proof.scientific_root};
    if (!leaves || !VerifyEarlySampleAnswers(answer_scope,indices,*leaves,receipt.auditors,receipt.answers,budget)) {
        return {};
    }
    return VerifiedEarlyReceiptProof{*seed,indices};
}

} // namespace pgn::core::compact_gold_audit
