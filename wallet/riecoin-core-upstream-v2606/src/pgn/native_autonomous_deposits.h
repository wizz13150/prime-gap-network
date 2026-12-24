// MIT. Public centile commitments available in the block that includes each report.
#pragma once

#include <pgn/native_compact_gold_claim.h>
#include <pgn/payable_gaps.h>
#include <pubkey.h>

#include <algorithm>
#include <array>
#include <bit>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace pgn::core::compact_gold_audit {

inline constexpr std::string_view AutonomousDepositTag{"PGN-A2-DEPOSIT-1"};
// The same deposit followed by the payable gaps of the ticket (payable_gaps.h).
inline constexpr std::string_view PayableGapsDepositTag{"PGN-A2-DEPOSIT-2"};
static_assert(AutonomousDepositTag.size() == PayableGapsDepositTag.size());
inline constexpr size_t AutonomousDepositBytes{PartitionCount * sizeof(Hash)};
static_assert(PartitionCount == 100 && TreeWidth == 128 && AutonomousDepositBytes == 3200);

// Wire limits shared with gold_audit_proof.py and autonomous_deposit.read_claim.
// The historical Gold decoders keep their original budgets.
inline constexpr size_t AutonomousScriptBytes{512};
inline constexpr size_t AutonomousSignatureBytes{10000};
inline constexpr size_t AutonomousClaimScriptBytes{AutonomousSignatureBytes + AutonomousScriptBytes + 650};

inline WireBudget AutonomousClaimBudget(WireBudget budget)
{
    budget.scripts.script_bytes = std::min(budget.scripts.script_bytes, AutonomousScriptBytes);
    budget.scripts.signature_bytes = std::min(budget.scripts.signature_bytes, AutonomousSignatureBytes);
    return budget;
}

inline bool FitsAutonomousClaim(const GoldClaim& report, WireBudget budget)
{
    const auto encoded = BuildGoldClaimScript(report, AutonomousClaimBudget(budget));
    return encoded && encoded->size() <= AutonomousClaimScriptBytes;
}

// A batch ticket gets one draw on the branch. Its subject is the same as
// for settlement, so another owner on this range still has an independent
// ticket. A Gold uses the existing physical claim and follow-up facts.
inline uint256 AutonomousTicketDepositKey(const uint256& chain, const GoldClaim& report)
{
    return (HashWriter{TaggedHash("PGN/A2/TICKET-DEPOSIT/1")} << chain <<
            TicketAuditSubject(report.request, report.owner)).GetHash();
}

// The path is added only after the owner has sent the signed report.
inline uint256 AutonomousDepositBinding(const GoldClaim& report)
{
    if (!report.lease) return {};
    HashWriter writer{TaggedHash("PGN/A2/DEPOSIT-BINDING/1")};
    return (writer << report.request << report.range << report.round << report.owner <<
            report.proof.count_root << report.proof.scientific_root << report.proof.owner_signature <<
            GoldClaimLeaseBinding(*report.lease)).GetHash();
}

// `payable_gaps`: PayableGapsKnown holds for the block. Otherwise the new mark means nothing, as before the rule.
inline bool IsAutonomousDeposit(const CScript& script, bool payable_gaps)
{
    CScript::const_iterator cursor;
    opcodetype op;
    return wire_detail::IsTag(script, cursor, op, AutonomousDepositTag) ||
           (payable_gaps && wire_detail::IsTag(script, cursor, op, PayableGapsDepositTag));
}

struct AutonomousDeposit {
    GoldClaim report;
    std::optional<PayableGaps> gaps; // empty: a deposit from before the rule
};

// Both wire formats carry one assigned claim. Before using the common
// minimal-push decoder, require a data push for the embedded payload.
inline std::optional<GoldClaim> ReadAutonomousClaim(CScript script, WireBudget budget)
{
    CScript::const_iterator cursor;
    opcodetype op;
    if (script.size() > AutonomousClaimScriptBytes ||
        !wire_detail::IsTag(script, cursor, op, AssignedGoldClaimTag) ||
        !script.GetOp(cursor, op) || op > OP_PUSHDATA4 || cursor != script.end()) return {};
    CMutableTransaction envelope;
    envelope.vout.emplace_back(0, std::move(script));
    auto report = ReadGoldClaim(CTransaction{std::move(envelope)}, AutonomousClaimBudget(budget));
    if (!report || report->round != 0 || !report->lease || !report->lease->epoch ||
        report->lease->epoch->ordinal != report->range || report->lease->issuer != report->owner) return {};
    // VerifyAssignedGoldClaim authenticates the epoch identity and signed
    // assignment against the actual chain and plan at admission.
    return report;
}

// The owner signs once, before a parent or beacon is known. The winning claim
// still needs its separate parent signature in VerifyGoldClaim.
inline bool VerifyAutonomousReportSignature(const uint256& chain, const GoldClaim& report,
                                             ScriptWorkBudget budget)
{
    if (!ValidGoldClaimShape(report, budget)) return false;
    const auto identity = ReportIdentity({ToHash(chain), ToHash(report.request)},
                                         report.proof.count_root, report.proof.scientific_root);
    return VerifyScriptWork({chain, uint256{identity}, report.request}, report.owner,
                            report.proof.owner_signature, budget).proof.has_value();
}

// A single canonical assigned claim script, prefixed with its CompactSize,
// followed immediately by the 100 raw x-only points in partition order, then
// by the payable gaps under their own mark. only: the deposit of this request, any other is left before its points are read.
inline std::optional<AutonomousDeposit> ReadAutonomousDeposit(const CTxOut& output, WireBudget budget, bool payable_gaps,
                                                              const uint256* only = nullptr)
{
    const auto& script = output.scriptPubKey;
    CScript::const_iterator cursor;
    opcodetype op;
    const bool lists = payable_gaps && wire_detail::IsTag(script, cursor, op, PayableGapsDepositTag);
    if (output.nValue != 0 || (!lists && !wire_detail::IsTag(script, cursor, op, AutonomousDepositTag)) ||
        size_t(op) != AutonomousDepositTag.size() ||
        (size_t(script.end() - cursor) > budget.payload_bytes &&
         size_t(script.end() - cursor) - budget.payload_bytes > 5)) return {};
    std::vector<uint8_t> payload;
    if (!script.GetOp(cursor, op, payload) || op > OP_PUSHDATA4 || cursor != script.end() ||
        !CheckMinimalPush(payload, op) || payload.size() <= AutonomousDepositBytes ||
        payload.size() > budget.payload_bytes) return {};
    try {
        DataStream stream{std::as_bytes(std::span{payload})};
        auto script_field = wire_detail::ReadScript(stream, AutonomousClaimScriptBytes);
        if (lists ? stream.size() <= AutonomousDepositBytes : stream.size() != AutonomousDepositBytes) return {};
        auto report = ReadAutonomousClaim(std::move(script_field), budget);
        if (!report || !report->lease || report->proof.report_index != 0 ||
            !report->proof.report_path.empty() || (only && report->request != *only)) return {};

        std::array<Hash, TreeWidth> level;
        for (size_t i = 0; i < PartitionCount; ++i) {
            stream >> level[i];
            if (!XOnlyPubKey{level[i]}.IsFullyValid()) return {};
        }
        const auto pad = detail::Final(detail::Domain("PGN/GOLD/AUDIT-PAD/1"));
        std::fill(level.begin() + PartitionCount, level.end(), pad);
        std::optional<PayableGaps> gaps;
        if (lists) {
            const std::span wire{reinterpret_cast<const uint8_t*>(stream.data()), stream.size()};
            gaps = DecodePayableGaps(wire);
            if (!gaps) return {};
            level[PartitionCount] = PayableGapsLeaf(wire);
        }
        for (size_t width = TreeWidth; width > 1; width /= 2) {
            for (size_t i = 0; i < width / 2; ++i)
                level[i] = detail::Parent(level[2 * i], level[2 * i + 1]);
        }
        if (level.front() != report->proof.count_root) return {};
        return AutonomousDeposit{std::move(*report), std::move(gaps)};
    } catch (const std::ios_base::failure&) {
        return {};
    }
}

// Rebuild the entire owned batch, including the winning path. Request order
// compares the serialized bytes of uint256, as in ReportBatch's _id sort.
template <typename CheckAssignment>
inline bool VerifyAutonomousDeposits(const CTransaction& coinbase, const uint256& chain,
    const GoldClaim& winner, const Hash& batch, WireBudget budget, bool payable_gaps, CheckAssignment check_deposit)
{
    if (!winner.lease || !FitsAutonomousClaim(winner, budget)) return false;
    std::vector<Hash> level;
    uint256 previous;
    bool found_winner = false;
    for (const auto& output : coinbase.vout) {
        if (!IsAutonomousDeposit(output.scriptPubKey, payable_gaps)) continue;
        if (level.size() == (size_t{1} << MaximumReportPath)) return false;
        auto deposit = ReadAutonomousDeposit(output, budget, payable_gaps);
        if (!deposit) return false;
        auto* const report = &deposit->report;
        if (!level.empty() && !(previous < report->request)) return false;
        if (report->request == winner.request) {
            if (level.size() != winner.proof.report_index || report->range != winner.range ||
                report->round != winner.round || report->owner != winner.owner ||
                report->proof.count_root != winner.proof.count_root ||
                report->proof.scientific_root != winner.proof.scientific_root ||
                GoldClaimLeaseBinding(*report->lease) != GoldClaimLeaseBinding(*winner.lease)) return false;
            found_winner = true;
        }
        if (!VerifyAutonomousReportSignature(chain, *report, budget.scripts) || !check_deposit(*deposit))
            return false;
        if (report->request != winner.request) {
            // Every ticket receipt adds one sibling per level. Size it with
            // the actual encoder, including any change in push framing.
            report->proof.report_path.resize(winner.proof.report_path.size());
            if (!FitsAutonomousClaim(*report, budget)) return false;
        }
        const auto identity = ReportIdentity({ToHash(chain), ToHash(report->request)},
                                             report->proof.count_root, report->proof.scientific_root);
        level.push_back(ReportOwnedLeaf(identity, report->owner));
        previous = report->request;
    }
    if (!found_winner || std::bit_ceil(level.size()) != (size_t{1} << winner.proof.report_path.size()))
        return false;
    const auto pad = detail::Final(detail::Domain("PGN/GOLD/AUDIT-REPORT-BATCH-PAD/1"));
    level.resize(std::bit_ceil(level.size()), pad);
    size_t index = winner.proof.report_index;
    for (const auto& sibling : winner.proof.report_path) {
        if (level[index ^ 1] != sibling) return false;
        for (size_t i = 0; i < level.size() / 2; ++i)
            level[i] = ReportBatchParent(level[2 * i], level[2 * i + 1]);
        level.resize(level.size() / 2);
        index /= 2;
    }
    return level.front() == batch;
}

} // namespace pgn::core::compact_gold_audit
