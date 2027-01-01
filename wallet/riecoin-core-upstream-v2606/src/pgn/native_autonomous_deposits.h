// MIT. Public centile commitments available in the block that includes each report.
#pragma once

#include <pgn/native_compact_gold_claim.h>
#include <pgn/recent_readings.h>
#include <pubkey.h>
#include <sync.h>

#include <algorithm>
#include <array>
#include <bit>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace pgn::core::compact_gold_audit {

inline constexpr std::string_view AutonomousDepositTag{"PGN-A2-DEPOSIT-1"};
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

inline bool IsAutonomousDeposit(const CScript& script)
{
    CScript::const_iterator cursor;
    opcodetype op;
    return wire_detail::IsTag(script, cursor, op, AutonomousDepositTag);
}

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

// What this process has already checked, under a hash that covers all of it. Only a success is kept.
class CheckedProofs
{
public:
    static constexpr size_t GENERATION{4096};
    bool Known(const Hash& root)
    {
        LOCK(m_mutex);
        return m_recent.contains(root) || m_older.contains(root);
    }
    void Keep(const Hash& root)
    {
        LOCK(m_mutex);
        if (m_recent.size() >= GENERATION) m_older = std::exchange(m_recent, {});
        m_recent.insert(root);
    }

private:
    Mutex m_mutex;
    std::set<Hash> m_recent GUARDED_BY(m_mutex), m_older GUARDED_BY(m_mutex);
};

// The count roots whose hundred points are valid. One deposit is read when its block arrives, when it is connected and
// for every page that shows it, and each point costs a square root. The root commits to the points themselves.
inline CheckedProofs& ValidDepositPoints()
{
    static CheckedProofs points;
    return points;
}

// A single canonical assigned claim script, prefixed with its CompactSize,
// followed immediately by the 100 raw x-only points in partition order.
inline std::optional<GoldClaim> ReadAutonomousDeposit(const CTxOut& output, WireBudget budget)
{
    const auto& script = output.scriptPubKey;
    CScript::const_iterator cursor;
    opcodetype op;
    if (output.nValue != 0 || !wire_detail::IsTag(script, cursor, op, AutonomousDepositTag) ||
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
        if (stream.size() != AutonomousDepositBytes) return {};
        auto report = ReadAutonomousClaim(std::move(script_field), budget);
        if (!report || !report->lease || report->proof.report_index != 0 ||
            !report->proof.report_path.empty()) return {};

        std::array<Hash, TreeWidth> level;
        for (size_t i = 0; i < PartitionCount; ++i) stream >> level[i];
        const auto points = level;
        const auto pad = detail::Final(detail::Domain("PGN/GOLD/AUDIT-PAD/1"));
        std::fill(level.begin() + PartitionCount, level.end(), pad);
        for (size_t width = TreeWidth; width > 1; width /= 2) {
            for (size_t i = 0; i < width / 2; ++i)
                level[i] = detail::Parent(level[2 * i], level[2 * i + 1]);
        }
        if (!stream.empty() || level.front() != report->proof.count_root) return {};
        auto& checked = ValidDepositPoints();
        if (!checked.Known(level.front())) {
            for (size_t i = 0; i < PartitionCount; ++i)
                if (!XOnlyPubKey{points[i]}.IsFullyValid()) return {};
            checked.Keep(level.front());
        }
        return report;
    } catch (const std::ios_base::failure&) {
        return {};
    }
}

// The deposits of the last coinbases that were made ready before they are judged: every deposit output of the coinbase, in
// its order, all of them well formed. A coinbase that is not here is read output by output, as always.
inline RecentReadings<WireBudget, std::vector<GoldClaim>>& ReadyDeposits()
{
    static RecentReadings<WireBudget, std::vector<GoldClaim>> readings;
    return readings;
}

// Rebuild the entire owned batch, including the winning path. Request order
// compares the serialized bytes of uint256, as in ReportBatch's _id sort.
template <typename CheckAssignment>
inline bool VerifyAutonomousDeposits(const CTransaction& coinbase, const uint256& chain,
    const GoldClaim& winner, const Hash& batch, WireBudget budget, CheckAssignment check_assignment)
{
    if (!winner.lease || !FitsAutonomousClaim(winner, budget)) return false;
    std::vector<Hash> level;
    uint256 previous;
    bool found_winner = false;
    const auto ready = ReadyDeposits().Find(coinbase.GetHash().ToUint256(), budget);
    for (const auto& output : coinbase.vout) {
        if (!IsAutonomousDeposit(output.scriptPubKey)) continue;
        if (level.size() == (size_t{1} << MaximumReportPath)) return false;
        auto report = ready ? std::optional{ready->at(level.size())} : ReadAutonomousDeposit(output, budget);
        if (!report || (!level.empty() && !(previous < report->request))) return false;
        if (report->request == winner.request) {
            if (level.size() != winner.proof.report_index || report->range != winner.range ||
                report->round != winner.round || report->owner != winner.owner ||
                report->proof.count_root != winner.proof.count_root ||
                report->proof.scientific_root != winner.proof.scientific_root ||
                GoldClaimLeaseBinding(*report->lease) != GoldClaimLeaseBinding(*winner.lease)) return false;
            found_winner = true;
        }
        if (!VerifyAutonomousReportSignature(chain, *report, budget.scripts) || !check_assignment(*report))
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
