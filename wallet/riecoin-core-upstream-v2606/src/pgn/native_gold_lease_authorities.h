// Derive the same work-authority candidates from accepted audits on every node.
#pragma once

#include <pgn/native_report_audit.h>
#include <pgn/native_early_gold_accepted_history.h>

namespace pgn::core {

inline std::vector<CScript> NativeGoldLeaseAuthorities(const NativeAuditLedger& ledger)
{
    const auto script_less = [](const CScript& left, const CScript& right) {
        return std::ranges::lexicographical_compare(left, right);
    };
    std::map<uint256, CScript> signing_scripts;
    for (const auto& [request, report] : ledger) {
        if (!NativeAuditReportQualified(ledger, report) || !NativeAuditOperatorsIndependent(ledger, report)) continue;
        for (const auto& job : report.jobs) {
            const auto admitted = signing_scripts.try_emplace(NativeAuditOperator(ledger, job->actor), job->actor);
            if (!admitted.second && script_less(job->actor, admitted.first->second)) admitted.first->second = job->actor;
        }
    }
    std::vector<CScript> result;
    result.reserve(signing_scripts.size());
    for (const auto& [operator_id, script] : signing_scripts) result.push_back(script);
    std::ranges::sort(result, script_less);
    return result;
}

inline std::optional<std::vector<CScript>> ReadGoldLeaseAuthorities(const CCoinsView& view,
    const CBlockIndex& parent, const NativeRequestHistoryArchive& history,
    const RangePolicyReadBudget& policy, const RangeScheduleBudget& schedule, ScriptWorkBudget scripts)
{
    auto ledger = ReadNativeAuditLedger(view,parent,history,policy,schedule,scripts,ReplayCacheStorage::MemoryOnly);
    if (!ledger) return {};
    if (parent.nHeight > 0) {
        const auto* manager = history.BlockSource();
        if (!manager || !AppendAcceptedEarlyGoldAudits(*manager,view,history,parent,1,parent.nHeight,*ledger))
            return {};
    }
    return NativeGoldLeaseAuthorities(*ledger);
}

} // namespace pgn::core
