// Copyright (c) 2026 The PGN developers. MIT.
// The audited report a rosette claim belongs to. A claim names its report by its request: the Gold's and, from
// TicketRosettesActive on, the ticket's audited without a Gold. Both can exist for one range, from two miners.
#pragma once

#include <pgn/canonical_encoding.h>
#include <pgn/gold_chain_rules.h>
#include <pgn/gold_rosette_claim_wire.h>
#include <pgn/native_report_audit.h>

#include <algorithm>
#include <iterator>
#include <limits>
#include <map>
#include <string_view>

namespace pgn::core {

using RosetteReports = std::multimap<uint256, const NativeReportAudit*>;

// A Gold's row is kept under its request, a ticket's under the key of its audit fact.
inline RosetteReports RosetteReportsAt(const NativeAuditLedger& audits, int32_t carrier_height)
{
    const bool tickets = TicketRosettesActive(GoldChainRulesFor(audits.audit_chain), carrier_height);
    RosetteReports reports;
    for (const auto& [key, audit] : audits) {
        if (tickets || key == audit.report.commitment.request) reports.emplace(audit.report.commitment.request, &audit);
    }
    return reports;
}

// Commitment only: the claim's segment is one of this report.
inline bool RosetteClaimInReport(const GoldRosetteClaimProof& claim, const NativeReportAudit& audit)
{
    if (!audit.details_root) return false;
    auto root = *audit.details_root;
    if (const auto& roots = claim.opened_roots) {
        if (CombinedGoldScientificRoot(roots->first, roots->second) != root) return false;
        root = roots->first;
    }
    const auto& bytes = claim.evidence.segment_bytes;
    // The same limits encode the nodes and the root of the report, which can be longer than a short segment.
    const EncodingLimits limits{bytes.size(), bytes.size() + 256, 32, audit.range.segments};
    try {
        return verifySegment(audit.range, decodeSegment(audit.range, bytes, limits), claim.evidence.inclusion, root,
                             limits, AuditSha);
    } catch (const std::invalid_argument&) {
        return false;
    }
}

// When two reports share the request, the claim's own proof says which one holds it. `before`: the block that carries the
// claim; an audit it carries itself, or a later one, was unknown to it.
inline const NativeReportAudit* RosetteReport(const RosetteReports& reports, const GoldRosetteClaimProof& claim,
                                              int32_t before = std::numeric_limits<int32_t>::max())
{
    const auto [first, last] = reports.equal_range(claim.request);
    for (auto it = first; it != last; ++it) {
        if (it->second->report.height >= before) continue;
        if (std::next(first) == last || RosetteClaimInReport(claim, *it->second)) return it->second;
    }
    return nullptr;
}

// The gap a proof certifies: its first prime and its length. The proof itself is not checked.
inline std::pair<Integer, Integer> ReadCertifiedGap(std::span<const uint8_t> scientific, const EncodingLimits& limits)
{
    detail::Reader reader{scientific, limits};
    constexpr std::string_view current{"PGN certified gap V2"};
    reader.domain(scientific.size() > current.size() && std::ranges::equal(scientific.first(current.size()), current) ?
                      current : "PGN certified gap V1");
    auto lower = reader.integer(), gap = reader.integer();
    if (lower < 3 || gap <= 0 || gap > (Integer{1} << 32)) throw std::invalid_argument("Invalid accepted Gold gap");
    return {std::move(lower), std::move(gap)};
}

} // namespace pgn::core
