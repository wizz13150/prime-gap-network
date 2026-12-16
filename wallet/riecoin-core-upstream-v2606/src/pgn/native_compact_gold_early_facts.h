// MIT. Derived active-chain keys for already verified Gold audit receipts.
#pragma once

#include <coins.h>
#include <hash.h>
#include <pgn/fact_chainstate.h>
#include <pgn/gold_chain_rules.h>
#include <pgn/native_gold_claim_lease.h>

#include <algorithm>
#include <set>
#include <span>

namespace pgn::core::compact_gold_audit {

struct EarlyGoldAuditFact {
    uint64_t range;
    uint256 request;
    uint256 report;
    std::optional<GoldLeaseEpochReference> epoch;
    uint256 lease_binding;
    CScript owner;
    std::array<CScript, 2> auditors;
    // A report of a batch that is not its block's Gold (chains that audit every report): its audit is
    // recorded under its owned leaf only. It never closes its range and never takes its request, so a
    // rival's ticket or a Gold on the same range is still audited (audit of cfa954e, 10 Dec 2026).
    bool batch_member{false};
    uint256 leaf{};

    bool MatchesClaim(const std::optional<GoldLeaseEpochReference>& reference, const uint256& binding,
                      const CScript& script, const uint256& requested, uint64_t claimed_range,
                      const uint256& claimed_report) const
    {
        return epoch == reference && lease_binding == binding && owner == script &&
               request == requested && range == claimed_range && report == claimed_report;
    }
};

inline uint256 GoldPhysicalClaimKey(const uint256& chain, uint64_t range)
{
    HashWriter writer{TaggedHash("PGN/GOLD/PHYSICAL-RANGE-CLAIM/1")};
    return (writer << chain << range).GetHash();
}

inline uint256 EarlyGoldAuditRangeKey(const uint256& chain, uint64_t range)
{
    return (HashWriter{TaggedHash("PGN/GOLD/CERTIFIED-RANGE/1")} << chain << range).GetHash();
}

inline uint256 EarlyGoldAuditRequestKey(const uint256& chain, const uint256& request)
{
    return (HashWriter{TaggedHash("PGN/GOLD/CERTIFIED-REQUEST/1")} << chain << request).GetHash();
}

// A ticket without a Gold is audited once per request and owner, whatever its counts: a new blind changes the
// report's roots and its batch leaf, never this subject (audit of 9b62b8f, 10 Dec 2026). A rival keeps its own.
inline uint256 TicketAuditSubject(const uint256& request, const CScript& owner)
{
    return (HashWriter{TaggedHash("PGN/GOLD/TICKET-AUDIT/1")} << request << owner).GetHash();
}

inline uint256 EarlyReportAuditKey(const uint256& chain, const uint256& subject)
{
    return (HashWriter{TaggedHash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1")} << chain << subject).GetHash();
}

// The range of a settled ticket report, recorded only while UniqueTicketsActive.
inline uint256 EarlyTicketRangeKey(const uint256& chain, uint64_t range)
{
    return (HashWriter{TaggedHash("PGN/GOLD/CERTIFIED-TICKET-RANGE/1")} << chain << range).GetHash();
}

// While UniqueTicketsActive: no further ticket report may be settled on this range.
inline bool TicketRangeTaken(const CCoinsView& view, const uint256& chain, uint64_t range)
{
    return view.GetPgnFact(EarlyTicketRangeKey(chain, range)) ||
           view.GetPgnFact(EarlyGoldAuditRangeKey(chain, range)) ||
           view.GetPgnFact(GoldPhysicalClaimKey(chain, range));
}

// unique_tickets: UniqueTicketsActive at the height of the block that carries the receipts.
inline bool CheckEarlyGoldAuditFacts(const CCoinsView& view, const uint256& chain,
                                     std::span<const EarlyGoldAuditFact> receipts, bool unique_tickets)
{
    std::set<uint64_t> ranges, tickets;
    std::set<uint256> requests, leaves;
    for (const auto& receipt : receipts) {
        if (receipt.batch_member) {
            if (receipt.report.IsNull() || receipt.leaf.IsNull() || !leaves.insert(receipt.leaf).second ||
                view.GetPgnFact(EarlyReportAuditKey(chain, receipt.leaf))) return false;
            if (unique_tickets && (!tickets.insert(receipt.range).second ||
                TicketRangeTaken(view, chain, receipt.range))) return false;
            continue;
        }
        if (receipt.report.IsNull() || !ranges.insert(receipt.range).second ||
            receipt.request.IsNull() || !requests.insert(receipt.request).second ||
            view.GetPgnFact(EarlyGoldAuditRangeKey(chain, receipt.range)) ||
            view.GetPgnFact(EarlyGoldAuditRequestKey(chain, receipt.request))) return false;
    }
    return std::ranges::none_of(tickets, [&](uint64_t range) { return ranges.contains(range); });
}

inline bool AppendEarlyGoldAuditFacts(FactHistoryStep& step, const CCoinsView& view,
                                      std::span<const EarlyGoldAuditFact> receipts, bool unique_tickets)
{
    if (receipts.empty()) return true;
    auto& forward = step.forward;
    if (!CheckEarlyGoldAuditFacts(view, forward.after.chain, receipts, unique_tickets)) return false;
    for (const auto& receipt : receipts) {
        const FactClaim claim{receipt.report, forward.after.tip};
        if (receipt.batch_member) {
            forward.changes.push_back({EarlyReportAuditKey(forward.after.chain, receipt.leaf), {}, claim});
            if (unique_tickets)
                forward.changes.push_back({EarlyTicketRangeKey(forward.after.chain, receipt.range), {}, claim});
            continue;
        }
        forward.changes.push_back({EarlyGoldAuditRangeKey(forward.after.chain, receipt.range), {}, claim});
        forward.changes.push_back({EarlyGoldAuditRequestKey(forward.after.chain, receipt.request), {}, claim});
    }
    std::sort(forward.changes.begin(), forward.changes.end(),
             [](const auto& first, const auto& second) { return first.fact < second.fact; });
    return step.Valid();
}

} // namespace pgn::core::compact_gold_audit
