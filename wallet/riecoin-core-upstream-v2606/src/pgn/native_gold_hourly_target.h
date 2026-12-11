// Copyright (c) 2026 The PGN developers. MIT.
// The hourly Gold target, read from the accepted blocks of one branch (ported from f776000).
#pragma once
#include <pgn/gold_hourly_target.h>
#include <pgn/native_early_gold_accepted_history.h>
#include <map>
namespace pgn::core::hourly_gold {

/** Audited tickets recorded in one accepted block: one early audit receipt per ticket report, and a
 *  report is audited only once on a branch (the audit pay ledger refuses a second receipt). */
inline std::optional<uint64_t> AuditedTickets(const CCoinsView& view, const CBlockIndex& tip, const CBlockIndex& block,
    const uint256& chain, const NativeRequestHistoryArchive& history)
{
    AssertLockHeld(cs_main);
    static std::map<uint256, uint64_t> known; // A block never changes.
    if (const auto found = known.find(block.GetBlockHash()); found != known.end()) return found->second;
    const auto* manager = history.BlockSource();
    if (!manager) return {};
    NativeAuditLedger ledger;
    ledger.audit_chain = chain;
    ledger.audit_operator_rules = NativeAuditOperatorRules{chain, 1};
    ledger.public_admission = true;
    if (!AppendAcceptedEarlyGoldAudits(*manager, view, history, tip, block.nHeight, block.nHeight, ledger)) return {};
    if (known.size() >= 4096) known.clear();
    return known[block.GetBlockHash()] = ledger.size();
}
} // namespace pgn::core::hourly_gold
