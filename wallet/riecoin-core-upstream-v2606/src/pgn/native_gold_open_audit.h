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
//   of its entries ranks below the window, which starts at draw.start and
//   widens by draw.step per block after the beacon, up to draw.limit. Past the
//   limit nobody new may answer. The values live in the rule table
//   (gold_chain_rules.h, OpenGoldAuditDraw).
// - Bootstrap: while fewer than draw.bootstrap_authors distinct authors (other
//   than the miner) are in the list, any two distinct non-miners answer.
// - Solo bootstrap (claims from draw.rules.solo_from_height on): during the
//   bootstrap the miner may answer too, and one author may give both answers,
//   so a miner alone or two miners are audited (9 Dec 2026, Alex: the strict
//   rule above left them with no audit at all).
// - Free auditors (claims from draw.rules.free_from_height on): the solo rule
//   at any number of authors. Everybody answers, one author twice included,
//   and the window is no longer read (Alex, 20 and 21 Dec 2026).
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
    GoldAuditDrawRules rules{OpenGoldAuditDraw};
    bool bootstrap{true};
    bool solo{false};  // Bootstrap with the solo rule: set by SetSoloBootstrap from the claim height.
    std::vector<CScript> ranked; // Entry authors in rank order (an author may repeat).
};

inline GoldAuditDraw DrawGoldAuditors(std::span<const GoldWorkEntry> entries, const uint256& beacon,
                                      const CScript& owner, const GoldAuditDrawRules& rules = OpenGoldAuditDraw)
{
    std::vector<std::pair<uint256, const CScript*>> ranked;
    std::set<CScript> authors;
    ranked.reserve(entries.size());
    static const HashWriter tagged{TaggedHash("PGN/GOLD/AUDITOR-DRAW/1")};
    HashWriter seeded{tagged};
    seeded << beacon;
    for (const auto& entry : entries) {
        if (entry.author == owner || entry.author.empty() || entry.author.IsUnspendable()) continue;
        ranked.emplace_back((HashWriter{seeded} << entry.work).GetHash(),
                            &entry.author);
        authors.insert(entry.author);
    }
    std::ranges::sort(ranked, [](const auto& a, const auto& b) {
        return a.first == b.first ? std::ranges::lexicographical_compare(*a.second, *b.second) : a.first < b.first;
    });
    GoldAuditDraw draw;
    draw.rules = rules;
    draw.bootstrap = authors.size() < rules.bootstrap_authors;
    for (const auto& [rank, author] : ranked) draw.ranked.push_back(*author);
    return draw;
}

// The solo rule depends on the height of the claim block, the same for every node judging this audit.
inline void SetSoloBootstrap(GoldAuditDraw& draw, int32_t claim_height)
{
    draw.solo = draw.bootstrap && draw.rules.solo_from_height > 0 && claim_height >= draw.rules.solo_from_height;
    // Free auditors: past the bootstrap too, as during it. Bench zero-doublon47 (20 Dec 2026): with 25 miners the
    // same two ranked authors were the only ones allowed to audit. Bench zero-doublon62 (21 Dec 2026): the two cards
    // of one miner computed the two audits of a ticket, and the second answer was refused.
    if (draw.rules.free_from_height > 0 && claim_height >= draw.rules.free_from_height) draw.bootstrap = draw.solo = true;
}

inline uint32_t GoldAuditDrawWindow(uint32_t blocks_after_beacon, const GoldAuditDrawRules& rules = OpenGoldAuditDraw)
{
    const uint64_t window = rules.start + uint64_t{rules.step} * blocks_after_beacon;
    return uint32_t(std::min<uint64_t>(window, rules.limit));
}

inline bool GoldAuditorDrawn(const GoldAuditDraw& draw, const CScript& actor, const CScript& owner,
                             uint32_t blocks_after_beacon)
{
    if (actor.empty() || actor.IsUnspendable()) return false;
    if (draw.solo) return true;
    if (actor == owner) return false;
    if (draw.bootstrap) return true;
    const auto window = std::min<size_t>(GoldAuditDrawWindow(blocks_after_beacon, draw.rules), draw.ranked.size());
    return std::find(draw.ranked.begin(), draw.ranked.begin() + window, actor) != draw.ranked.begin() + window;
}

// Two answers, two distinct authors, neither the miner, both drawn; under the solo rule, any two answers
// (the miner's own included, or one author twice). The challenger is never the miner.
inline bool GoldOpenAuditorsAllowed(const GoldAuditDraw& draw, const std::array<CScript, 2>& auditors,
                                    const CScript& challenger, const CScript& owner, uint32_t blocks_after_beacon)
{
    return challenger != owner && !challenger.empty() && !challenger.IsUnspendable() &&
        (auditors[0] != auditors[1] || draw.solo) &&
        GoldAuditorDrawn(draw, auditors[0], owner, blocks_after_beacon) &&
        GoldAuditorDrawn(draw, auditors[1], owner, blocks_after_beacon);
}

} // namespace pgn::core::compact_gold_audit
