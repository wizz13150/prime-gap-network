// MIT. Authentication for a pre-Gold audit challenge.
#pragma once

#include <hash.h>
#include <pgn/script_work_proof.h>
#include "native_compact_gold_counts.h"

namespace pgn::core::compact_gold_audit {

struct EarlyAuditScope {
    uint256 chain;
    uint256 parent;
    uint256 request;
    CScript owner;
    CScript challenger;
};

inline HashWriter EarlyAuditContext(const std::string& tag, const EarlyAuditScope& scope)
{
    auto hash=TaggedHash(tag);
    hash << scope.chain << scope.parent << scope.request << scope.owner << scope.challenger;
    return hash;
}

inline uint256 EarlyAuditSeal(const EarlyAuditScope& scope, const uint256& nonce)
{
    return (EarlyAuditContext("PGN/GOLD/EARLY-AUDIT-SEAL/1",scope) << nonce).GetHash();
}

inline uint256 EarlyAuditPledge(const EarlyAuditScope& scope, const uint256& seal)
{
    return (EarlyAuditContext("PGN/GOLD/EARLY-AUDIT-PLEDGE/1",scope) << seal).GetHash();
}

inline uint256 EarlyAuditReport(const EarlyAuditScope& scope, const uint256& seal, const uint256& report)
{
    return (EarlyAuditContext("PGN/GOLD/EARLY-AUDIT-REPORT/1",scope) << seal << report).GetHash();
}

inline uint256 EarlyAuditSeed(const EarlyAuditScope& scope, const uint256& seal,
    const uint256& report, const uint256& nonce)
{
    return (EarlyAuditContext("PGN/GOLD/EARLY-AUDIT-SEED/1",scope) << seal << report << nonce).GetHash();
}

// The caller authorizes the two principals from the exact accepted branch.
// Signatures bind the opening to the reporter and to the prior challenge.
// The enrolled challenger's service must enforce the order of pledge, report
// and opening. This check alone does not attest when the messages were sent.
inline std::optional<uint256> VerifyEarlyAuditQuote(const EarlyAuditScope& scope, const uint256& nonce,
    const uint256& report, const Bytes& challenger_signature, const Bytes& owner_signature,
    ScriptWorkBudget budget)
{
    if (scope.chain.IsNull() || scope.parent.IsNull() || scope.request.IsNull() ||
        nonce.IsNull() || report.IsNull() || scope.owner==scope.challenger) return {};
    const auto seal=EarlyAuditSeal(scope,nonce);
    if (!VerifyScriptWork({scope.chain,EarlyAuditPledge(scope,seal),scope.parent},
            scope.challenger,challenger_signature,budget).proof ||
        !VerifyScriptWork({scope.chain,EarlyAuditReport(scope,seal,report),scope.parent},
            scope.owner,owner_signature,budget).proof) return {};
    return EarlyAuditSeed(scope,seal,report,nonce);
}

inline bool VerifyEarlySampleAnswers(const SignedAuditScope& scope, const Partitions& indices,
    const SampleLeaves& leaves, const std::array<CScript,SlotCount>& actors,
    const std::array<Bytes,SlotCount>& signatures, ScriptWorkBudget budget)
{
    const uint256 chain{scope.report.chain}, seed{scope.seed_block};
    for (size_t slot = 0; slot < SlotCount; ++slot) {
        const auto answer = AnswerCommitment(scope,static_cast<uint8_t>(slot),indices[slot],leaves[slot]);
        if (!VerifyScriptWork({chain,uint256{answer},seed},actors[slot],signatures[slot],budget).proof) {
            return false;
        }
    }
    return true;
}

} // namespace pgn::core::compact_gold_audit
