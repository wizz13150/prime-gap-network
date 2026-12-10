// MIT. Signed verification of a compact Gold audit receipt.
#pragma once

#include "native_compact_gold_counts.h"
#include <pgn/script_work_proof.h>

#include <utility>

namespace pgn::core::compact_gold_audit {

inline constexpr size_t MaximumReportPath = 16;

struct ReportCommitmentProof {
    Hash count_root{};
    Hash scientific_root{};
    uint32_t report_index{};
    std::vector<Hash> report_path;
    std::vector<uint8_t> owner_signature;
};

struct Receipt : ReportCommitmentProof {
    Frontier count_opening;
    std::array<std::vector<uint8_t>,SlotCount> auditor_signatures;
    std::vector<uint8_t> owner_release;
};

// Supplied by native chain admission: the report root is in the coinbase of
// report_block, and both report_block and seed_block must be canonical ancestors
// of the candidate. Slot identities and partitions come from the native plan.
struct AuditContext {
    ReportScope report;
    Hash report_parent;
    Hash report_block;
    Hash seed_block;
    Hash report_batch_root;
    int32_t report_height;
    int32_t seed_height;
    CScript owner;
    std::array<CScript,SlotCount> auditors;
    Hash owner_operator;
    std::array<Hash,SlotCount> auditor_operators;
    Partitions partitions;
    bool allow_same_operator;
};

inline Hash ReportIdentity(const ReportScope& scope, const Hash& count_root, const Hash& scientific_root)
{
    auto writer = detail::Domain("PGN/GOLD/AUDIT-REPORT/1");
    detail::Put(writer,scope.chain);
    detail::Put(writer,scope.request);
    detail::Put(writer,count_root);
    detail::Put(writer,scientific_root);
    return detail::Final(writer);
}

inline Hash ReportBatchParent(const Hash& left, const Hash& right)
{
    auto writer = detail::Domain("PGN/GOLD/AUDIT-REPORT-BATCH/1");
    detail::Put(writer,left);
    detail::Put(writer,right);
    return detail::Final(writer);
}

// Chains that audit every report (GoldChainRules::report_audits_from): a batch leaf commits the report's owner
// as well, so the audit of a ticket without a Gold can only be its own miner's. The identity alone names no owner:
// anyone could otherwise sign the same identity and take the audit of another miner's ticket (audit of cfa954e,
// 10 Dec 2026). The owner still signs the identity itself (VerifyReportCommitment).
inline Hash ReportOwnedLeaf(const Hash& identity, const CScript& owner)
{
    auto writer = detail::Domain("PGN/GOLD/AUDIT-REPORT-OWNED/1");
    detail::Put(writer,identity);
    CSHA256 script;
    script.Write(owner.data(),owner.size());
    detail::Put(writer,detail::Final(script));
    return detail::Final(writer);
}

inline bool VerifyReportPath(Hash leaf, const Hash& root, uint32_t position, std::span<const Hash> path)
{
    if (path.size() > MaximumReportPath || position >= (uint32_t{1} << path.size())) return false;
    for (const auto& sibling : path) {
        leaf = position & 1 ? ReportBatchParent(sibling,leaf) : ReportBatchParent(leaf,sibling);
        position >>= 1;
    }
    return leaf == root;
}

inline bool VerifyReportCommitment(const ReportCommitmentProof& proof, const ReportScope& scope,
                                   const Hash& batch_root, const uint256& parent, const CScript& owner,
                                   ScriptWorkBudget budget, bool owned = false)
{
    if (uint256{proof.count_root}.IsNull() || uint256{proof.scientific_root}.IsNull() ||
        uint256{batch_root}.IsNull()) return false;
    const auto identity = ReportIdentity(scope,proof.count_root,proof.scientific_root);
    const auto leaf = owned ? ReportOwnedLeaf(identity,owner) : identity;
    return VerifyReportPath(leaf,batch_root,proof.report_index,proof.report_path) &&
        VerifyScriptWork({uint256{scope.chain},uint256{identity},parent},owner,proof.owner_signature,budget).proof.has_value();
}

inline Hash ReleaseIdentity(const SignedAuditScope& scope,
                            const std::array<std::vector<uint8_t>,SlotCount>& auditor_signatures)
{
    auto writer = detail::Domain("PGN/GOLD/AUDIT-RELEASE/1");
    detail::Put(writer,ReportIdentity(scope.report,scope.count_root,scope.scientific_root));
    detail::Put(writer,scope.prior_block);
    detail::Put(writer,scope.seed_block);
    for (const auto& signature : auditor_signatures) {
        CSHA256 hash;
        hash.Write(signature.data(),signature.size());
        detail::Put(writer,detail::Final(hash));
    }
    return detail::Final(writer);
}

struct VerifiedReceipt;
std::optional<VerifiedReceipt> VerifyReceipt(const Receipt&, const AuditContext&, ScriptWorkBudget);

struct VerifiedReceipt {
private:
    SignedAuditScope m_scope;
    bool m_repeated_operator;
    VerifiedReceipt(SignedAuditScope scope, bool repeated_operator)
        : m_scope{std::move(scope)}, m_repeated_operator{repeated_operator} {}
    friend std::optional<VerifiedReceipt> VerifyReceipt(const Receipt&, const AuditContext&, ScriptWorkBudget);

public:
    const SignedAuditScope& Scope() const { return m_scope; }
    bool RepeatedOperator() const { return m_repeated_operator; }
};

inline std::optional<VerifiedReceipt> VerifyReceipt(const Receipt& receipt, const AuditContext& context,
                                                    ScriptWorkBudget budget)
{
    const uint256 chain{context.report.chain};
    const uint256 request{context.report.request};
    const uint256 prior_parent{context.report_parent};
    const uint256 prior{context.report_block};
    const uint256 seed{context.seed_block};
    if (chain.IsNull() || request.IsNull() || prior_parent.IsNull() || prior.IsNull() || seed.IsNull() ||
        prior_parent == prior || prior == seed || context.report_height <= 0 ||
        context.seed_height <= context.report_height || uint256{context.report_batch_root}.IsNull() ||
        uint256{receipt.count_root}.IsNull() || uint256{receipt.scientific_root}.IsNull() ||
        uint256{context.owner_operator}.IsNull() || uint256{context.auditor_operators[0]}.IsNull() ||
        uint256{context.auditor_operators[1]}.IsNull()) return {};

    const bool repeated = context.auditors[0] == context.owner || context.auditors[1] == context.owner ||
                          context.auditors[0] == context.auditors[1] ||
                          context.auditor_operators[0] == context.owner_operator ||
                          context.auditor_operators[1] == context.owner_operator ||
                          context.auditor_operators[0] == context.auditor_operators[1];
    if (repeated && !context.allow_same_operator) return {};

    if (!VerifyReportCommitment(receipt,context.report,context.report_batch_root,prior_parent,context.owner,budget)) return {};
    const auto opened = VerifyOpening(receipt.count_root,context.partitions,receipt.count_opening);
    if (!opened) return {};

    const SignedAuditScope scope{context.report, context.report_block, context.seed_block,
                                 receipt.count_root, receipt.scientific_root};
    for (size_t slot = 0; slot < SlotCount; ++slot) {
        const auto work = AnswerCommitment(scope,static_cast<uint8_t>(slot),context.partitions[slot],(*opened)[slot]);
        const auto audit = VerifyScriptWork({chain,uint256{work},seed},context.auditors[slot],
                                            receipt.auditor_signatures[slot],budget);
        if (!audit.proof) return {};
    }
    const auto release = ReleaseIdentity(scope,receipt.auditor_signatures);
    if (!VerifyScriptWork({chain,uint256{release},seed},context.owner,receipt.owner_release,budget).proof) return {};
    return VerifiedReceipt{scope,repeated};
}

} // namespace pgn::core::compact_gold_audit

