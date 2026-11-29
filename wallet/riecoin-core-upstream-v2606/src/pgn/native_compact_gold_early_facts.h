// MIT. Derived active-chain keys for already verified Gold audit receipts.
#pragma once

#include <coins.h>
#include <hash.h>
#include <pgn/fact_chainstate.h>

#include <algorithm>
#include <set>
#include <span>

namespace pgn::core::compact_gold_audit {

struct EarlyGoldAuditFact {
    uint64_t range;
    uint256 request;
    uint256 report;
};

inline uint256 EarlyGoldAuditRangeKey(const uint256& chain, uint64_t range)
{
    return (HashWriter{TaggedHash("PGN/GOLD/CERTIFIED-RANGE/1")} << chain << range).GetHash();
}

inline uint256 EarlyGoldAuditRequestKey(const uint256& chain, const uint256& request)
{
    return (HashWriter{TaggedHash("PGN/GOLD/CERTIFIED-REQUEST/1")} << chain << request).GetHash();
}

inline bool CheckEarlyGoldAuditFacts(const CCoinsView& view, const uint256& chain,
                                     std::span<const EarlyGoldAuditFact> receipts)
{
    std::set<uint64_t> ranges;
    std::set<uint256> requests;
    for (const auto& receipt : receipts) {
        if (receipt.report.IsNull() || !ranges.insert(receipt.range).second ||
            receipt.request.IsNull() || !requests.insert(receipt.request).second ||
            view.GetPgnFact(EarlyGoldAuditRangeKey(chain, receipt.range)) ||
            view.GetPgnFact(EarlyGoldAuditRequestKey(chain, receipt.request))) return false;
    }
    return true;
}

inline bool AppendEarlyGoldAuditFacts(FactHistoryStep& step, const CCoinsView& view,
                                      std::span<const EarlyGoldAuditFact> receipts)
{
    if (receipts.empty()) return true;
    auto& forward = step.forward;
    if (!CheckEarlyGoldAuditFacts(view, forward.after.chain, receipts)) return false;
    for (const auto& receipt : receipts) {
        const FactClaim claim{receipt.report, forward.after.tip};
        forward.changes.push_back({EarlyGoldAuditRangeKey(forward.after.chain, receipt.range), {}, claim});
        forward.changes.push_back({EarlyGoldAuditRequestKey(forward.after.chain, receipt.request), {}, claim});
    }
    std::sort(forward.changes.begin(), forward.changes.end(),
             [](const auto& first, const auto& second) { return first.fact < second.fact; });
    return step.Valid();
}

} // namespace pgn::core::compact_gold_audit
