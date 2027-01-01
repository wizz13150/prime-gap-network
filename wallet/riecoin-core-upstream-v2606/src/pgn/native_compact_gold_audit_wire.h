// MIT. Canonical, bounded coinbase encoding for self-contained Gold receipts.
#pragma once

#include "native_compact_gold_audit_receipt.h"

#include <primitives/transaction.h>
#include <streams.h>

namespace pgn::core::compact_gold_audit {

inline constexpr std::string_view ReceiptTag{"PGN-GOLD-AUDIT-PROOF-1"};

struct ReceiptEntry {
    uint256 request;
    uint64_t range{};
    uint32_t round{};
    int32_t report_height{};
    int32_t seed_height{};
    CScript owner;
    std::array<CScript,SlotCount> auditors;
    Receipt proof;
};

struct WireBudget {
    size_t payload_bytes;
    size_t receipts;
    ScriptWorkBudget scripts;
    bool operator==(const WireBudget&) const = default;
};

namespace wire_detail {

inline std::vector<uint8_t> ReadBytes(DataStream& stream, size_t limit)
{
    const auto size = ReadCompactSize(stream);
    if (!size || size > limit || size > stream.size()) throw std::ios_base::failure("Invalid compact audit byte field");
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    stream.read(std::as_writable_bytes(std::span{bytes}));
    return bytes;
}

inline CScript ReadScript(DataStream& stream, size_t limit)
{
    const auto bytes = ReadBytes(stream,limit);
    return CScript{bytes.begin(),bytes.end()};
}

inline std::vector<Hash> ReadHashes(DataStream& stream, size_t limit)
{
    const auto size = ReadCompactSize(stream);
    if (size > limit || size > stream.size()/sizeof(Hash))
        throw std::ios_base::failure("Invalid compact audit proof size");
    std::vector<Hash> nodes(static_cast<size_t>(size));
    for (auto& node : nodes) stream >> node;
    return nodes;
}

inline void ReadReportProof(DataStream& stream, ReportCommitmentProof& proof, ScriptWorkBudget budget)
{
    stream >> proof.count_root >> proof.scientific_root >> proof.report_index;
    proof.report_path = ReadHashes(stream,MaximumReportPath);
    proof.owner_signature = ReadBytes(stream,budget.signature_bytes);
}

inline void WriteReportProof(DataStream& stream, const ReportCommitmentProof& proof)
{
    stream << proof.count_root << proof.scientific_root << proof.report_index << proof.report_path << proof.owner_signature;
}

inline bool ReportProofShape(const ReportCommitmentProof& proof, ScriptWorkBudget budget)
{
    return proof.report_path.size() <= MaximumReportPath &&
        proof.report_index < (uint32_t{1} << proof.report_path.size()) &&
        !uint256{proof.count_root}.IsNull() && !uint256{proof.scientific_root}.IsNull() &&
        !proof.owner_signature.empty() && proof.owner_signature.size() <= budget.signature_bytes;
}

inline ReceiptEntry ReadEntry(DataStream& stream, ScriptWorkBudget budget)
{
    ReceiptEntry entry;
    stream >> entry.request >> entry.range >> entry.round >> entry.report_height >> entry.seed_height;
    entry.owner = ReadScript(stream,budget.script_bytes);
    for (auto& auditor : entry.auditors) auditor = ReadScript(stream,budget.script_bytes);
    auto& proof = entry.proof;
    ReadReportProof(stream,proof,budget);
    proof.count_opening = ReadHashes(stream,MaximumFrontier);
    for (auto& signature : proof.auditor_signatures) signature = ReadBytes(stream,budget.signature_bytes);
    proof.owner_release = ReadBytes(stream,budget.signature_bytes);
    return entry;
}

inline void WriteEntry(DataStream& stream, const ReceiptEntry& entry)
{
    stream << entry.request << entry.range << entry.round << entry.report_height << entry.seed_height << entry.owner;
    for (const auto& auditor : entry.auditors) stream << auditor;
    const auto& proof = entry.proof;
    WriteReportProof(stream,proof);
    stream << proof.count_opening;
    for (const auto& signature : proof.auditor_signatures) stream << signature;
    stream << proof.owner_release;
}

inline bool Shape(const ReceiptEntry& entry, ScriptWorkBudget budget)
{
    const auto signature = [&](const auto& field) {
        return !field.empty() && field.size() <= budget.signature_bytes;
    };
    const auto actor = [&](const CScript& script) {
        return !script.empty() && script.size() <= budget.script_bytes && !script.IsUnspendable();
    };
    const auto& proof = entry.proof;
    return !entry.request.IsNull() && entry.report_height > 0 && entry.seed_height > entry.report_height &&
        actor(entry.owner) && std::ranges::all_of(entry.auditors,actor) &&
        ReportProofShape(proof,budget) &&
        !proof.count_opening.empty() && proof.count_opening.size() <= MaximumFrontier &&
        std::ranges::all_of(proof.auditor_signatures,signature) &&
        signature(proof.owner_release);
}

inline bool IsTag(const CScript& script, CScript::const_iterator& cursor, opcodetype& opcode,
                  std::string_view expected = ReceiptTag)
{
    cursor = script.begin();
    if (!script.GetOp(cursor,opcode) || opcode != OP_RETURN) return false;
    const auto push = cursor;
    if (!script.GetOp(cursor,opcode) || opcode > OP_PUSHDATA4) return false;
    const size_t overhead = opcode < OP_PUSHDATA1 ? 1 : opcode == OP_PUSHDATA1 ? 2 : opcode == OP_PUSHDATA2 ? 3 : 5;
    return size_t(cursor-push) == overhead+expected.size() &&
        std::equal(expected.begin(),expected.end(),push+overhead);
}

} // namespace wire_detail

inline std::optional<std::vector<ReceiptEntry>> DecodeReceipts(std::span<const uint8_t> bytes, WireBudget budget)
{
    if (bytes.empty() || bytes.size() > budget.payload_bytes) return {};
    try {
        DataStream stream{std::as_bytes(bytes)};
        const auto count = ReadCompactSize(stream);
        // Each receipt has at least the two roots and its request ID.
        if (!count || count > budget.receipts || count > stream.size()/96) return {};
        std::vector<ReceiptEntry> entries;
        entries.reserve(static_cast<size_t>(count));
        for (uint64_t i = 0; i < count; ++i) {
            auto entry = wire_detail::ReadEntry(stream,budget.scripts);
            if (!wire_detail::Shape(entry,budget.scripts) ||
                (!entries.empty() && !(entries.back().request < entry.request))) return {};
            entries.push_back(std::move(entry));
        }
        if (!stream.empty()) return {};
        return entries;
    } catch (const std::ios_base::failure&) {
        return {};
    }
}

inline std::optional<CScript> BuildReceiptScript(std::span<const ReceiptEntry> entries, WireBudget budget)
{
    if (entries.empty() || entries.size() > budget.receipts) return {};
    DataStream stream;
    WriteCompactSize(stream,entries.size());
    const uint256* previous = nullptr;
    for (const auto& entry : entries) {
        if ((previous && !(*previous < entry.request)) || !wire_detail::Shape(entry,budget.scripts)) return {};
        wire_detail::WriteEntry(stream,entry);
        if (stream.size() > budget.payload_bytes) return {};
        previous = &entry.request;
    }
    const auto* data = reinterpret_cast<const uint8_t*>(stream.data());
    return CScript{} << OP_RETURN << std::vector<uint8_t>{ReceiptTag.begin(),ReceiptTag.end()}
                      << std::vector<uint8_t>{data,data+stream.size()};
}

// The tag must be recognized even with a nonminimal push so that a malformed
// known proof cannot be ignored by downstream block validation.
inline bool HasReceiptScript(const CTransaction& coinbase)
{
    for (const auto& output : coinbase.vout) {
        CScript::const_iterator cursor;
        opcodetype opcode;
        if (wire_detail::IsTag(output.scriptPubKey,cursor,opcode)) return true;
    }
    return false;
}

inline std::optional<std::vector<ReceiptEntry>> ReadReceiptScript(const CTransaction& coinbase, WireBudget budget)
{
    std::optional<std::vector<ReceiptEntry>> entries;
    for (const auto& output : coinbase.vout) {
        const auto& script = output.scriptPubKey;
        CScript::const_iterator cursor;
        opcodetype opcode;
        if (!wire_detail::IsTag(script,cursor,opcode)) continue;
        if (entries || output.nValue != 0 || size_t(opcode) != ReceiptTag.size() ||
            (size_t(script.end()-cursor) > budget.payload_bytes &&
             size_t(script.end()-cursor)-budget.payload_bytes > 5)) return {};
        std::vector<uint8_t> payload;
        if (!script.GetOp(cursor,opcode,payload) || cursor != script.end() || !CheckMinimalPush(payload,opcode)) return {};
        entries = DecodeReceipts(payload,budget);
        if (!entries) return {};
    }
    return entries;
}

} // namespace pgn::core::compact_gold_audit

