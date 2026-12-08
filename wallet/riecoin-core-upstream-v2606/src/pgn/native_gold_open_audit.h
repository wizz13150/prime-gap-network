// MIT. Issuer-free Gold audits: auditors drawn among recent Gold owners.
// Active only on a genesis whose GoldChainRules say DrawnRecentWork.
//
// - The audit opens on the beacon: the block right after the claim block.
//   The sample seed is H(chain, beacon, request, report): the challenger's
//   nonce and identity no longer choose the samples.
// - The two answers come from two distinct authors, neither the miner, drawn
//   among the owners of the Gold claims of the GoldAuditWorkBlocks blocks
//   before the claim. One entry per Gold: an author weighs what it mined.
// - Entries are ranked by H(beacon, Gold block). An author may answer when one
//   of its entries ranks below the window, which starts at GoldAuditDrawStart
//   and widens by GoldAuditDrawStep per block after the beacon, up to
//   GoldAuditDrawLimit. Past the limit nobody new may answer.
// - Bootstrap: while fewer than GoldAuditBootstrapAuthors distinct authors
//   (other than the miner) are in the list, any two distinct non-miners answer.
#pragma once

#include <pgn/gold_chain_rules.h>
#include <hash.h>
#include <script/script.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <set>
#include <span>
#include <vector>

namespace pgn::core::compact_gold_audit {

inline constexpr int32_t GoldAuditWorkBlocks{288};
inline constexpr uint32_t GoldAuditDrawStart{2};
inline constexpr uint32_t GoldAuditDrawStep{2};
inline constexpr uint32_t GoldAuditDrawLimit{16};
inline constexpr size_t GoldAuditBootstrapAuthors{8};

inline bool OpenGoldAudits(const GoldChainRules& rules)
{
    return rules.SelfReservation() && rules.audits == GoldAuditRule::DrawnRecentWork;
}

inline uint256 GoldOpenAuditSeed(const uint256& chain, const uint256& beacon, const uint256& request,
                                 const uint256& report)
{
    return (HashWriter{TaggedHash("PGN/GOLD/OPEN-AUDIT-SEED/1")} << chain << beacon << request << report).GetHash();
}

// The seed a receipt's samples come from: unchanged on every issuer chain.
inline uint256 GoldAuditSampleSeed(const GoldChainRules& rules, const uint256& quoted, const uint256& chain,
                                   const uint256& beacon, const uint256& request, const uint256& report)
{
    return OpenGoldAudits(rules) ? GoldOpenAuditSeed(chain, beacon, request, report) : quoted;
}

struct GoldWorkEntry {
    CScript author;
    uint256 work; // The Gold block hash: one entry per accepted Gold.
};

struct GoldAuditDraw {
    bool bootstrap{true};
    std::vector<CScript> ranked; // Entry authors in rank order (an author may repeat).
};

inline GoldAuditDraw DrawGoldAuditors(std::span<const GoldWorkEntry> entries, const uint256& beacon,
                                      const CScript& owner)
{
    std::vector<std::pair<uint256, const CScript*>> ranked;
    std::set<CScript> authors;
    ranked.reserve(entries.size());
    for (const auto& entry : entries) {
        if (entry.author == owner || entry.author.empty() || entry.author.IsUnspendable()) continue;
        ranked.emplace_back((HashWriter{TaggedHash("PGN/GOLD/AUDITOR-DRAW/1")} << beacon << entry.work).GetHash(),
                            &entry.author);
        authors.insert(entry.author);
    }
    std::ranges::sort(ranked, [](const auto& a, const auto& b) {
        return a.first == b.first ? std::ranges::lexicographical_compare(*a.second, *b.second) : a.first < b.first;
    });
    GoldAuditDraw draw;
    draw.bootstrap = authors.size() < GoldAuditBootstrapAuthors;
    for (const auto& [rank, author] : ranked) draw.ranked.push_back(*author);
    return draw;
}

inline uint32_t GoldAuditDrawWindow(uint32_t blocks_after_beacon)
{
    const uint64_t window = GoldAuditDrawStart + uint64_t{GoldAuditDrawStep} * blocks_after_beacon;
    return uint32_t(std::min<uint64_t>(window, GoldAuditDrawLimit));
}

inline bool GoldAuditorDrawn(const GoldAuditDraw& draw, const CScript& actor, const CScript& owner,
                             uint32_t blocks_after_beacon)
{
    if (actor.empty() || actor.IsUnspendable() || actor == owner) return false;
    if (draw.bootstrap) return true;
    const auto window = std::min<size_t>(GoldAuditDrawWindow(blocks_after_beacon), draw.ranked.size());
    return std::find(draw.ranked.begin(), draw.ranked.begin() + window, actor) != draw.ranked.begin() + window;
}

// Two answers, two distinct authors, neither the miner, both drawn.
inline bool GoldOpenAuditorsAllowed(const GoldAuditDraw& draw, const std::array<CScript, 2>& auditors,
                                    const CScript& challenger, const CScript& owner, uint32_t blocks_after_beacon)
{
    return challenger != owner && !challenger.empty() && !challenger.IsUnspendable() &&
        auditors[0] != auditors[1] &&
        GoldAuditorDrawn(draw, auditors[0], owner, blocks_after_beacon) &&
        GoldAuditorDrawn(draw, auditors[1], owner, blocks_after_beacon);
}

} // namespace pgn::core::compact_gold_audit
