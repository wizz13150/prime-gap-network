// MIT. A batch is verified completely before it can change native audit state.
#pragma once

#include "native_compact_gold_genesis.h"

namespace pgn::core::compact_gold_audit {

inline bool HasReportBatchRoot(const CTransaction& transaction)
{
    for (const auto& output : transaction.vout) {
        CScript::const_iterator cursor;
        opcodetype opcode;
        if (wire_detail::IsTag(output.scriptPubKey,cursor,opcode,ReportBatchTag)) return true;
    }
    return false;
}

inline std::optional<std::map<uint256,VerifiedLaneReceipt>> VerifyReceiptBatch(const CCoinsView& view,
    const CBlockIndex& tip, const CBlockIndex& parent, const CTransaction& coinbase,
    const NativeRequestHistoryArchive& history, const RangePolicyReadBudget& policy_budget,
    RequestHistoryArchiveBudget archive_budget, const NativeAuditLedger& ledger, WireBudget wire)
{
    if (HasReportBatchRoot(coinbase) && !ReadReportBatchRoot(coinbase)) return {};
    for (const auto& output : coinbase.vout) {
        if (IsCompactAuditOpening(output.scriptPubKey) || IsNativeAuditScript(output.scriptPubKey)) return {};
    }
    std::map<uint256,VerifiedLaneReceipt> pending;
    if (!HasReceiptScript(coinbase)) return pending;

    const auto entries = ReadReceiptScript(coinbase,wire);
    if (!entries) return {};
    const auto policy = ReadChainRangePolicy(view,tip,history,archive_budget,policy_budget);
    if (!policy.policy) return {};
    GoldPlanCache plans;
    for (const auto& entry : *entries) {
        const auto* assignment = entry.report_height > 0 ? parent.GetAncestor(entry.report_height-1) : nullptr;
        if (!assignment) return {};
        const auto* lane = ReadGoldPlanForRequest(view,tip,*assignment,history,archive_budget,
            *policy.policy,wire.scripts,entry.range,entry.request,plans);
        if (!lane) return {};
        auto projected = VerifyLaneReceipt(view,tip,parent,history,archive_budget,wire.scripts,
                                           *policy.policy,*lane,ledger,entry);
        if (!projected || !pending.emplace(entry.request,std::move(*projected)).second) return {};
    }
    return pending;
}

} // namespace pgn::core::compact_gold_audit

