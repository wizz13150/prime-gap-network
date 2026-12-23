// MIT. Issuer-free Gold tickets: the owner signs its own reservation.
// Active only on a genesis whose GoldChainRules say SelfReservation.
#pragma once

#include <pgn/gold_chain_rules.h>
#include <pgn/native_gold_claim_lease.h>
#include <pgn/native_gold_ticket_assignment.h>
#include <crypto/common.h>

#include <array>
#include <limits>
#include <optional>
#include <span>

namespace pgn::core::compact_gold_audit {

// Bound to the genesis only, never to a block: a reservation stays valid on every
// branch of the same chain, and cannot be replayed on another chain.
inline uint256 GoldSelfReservationIdentity(const uint256& chain)
{
    return (HashWriter{TaggedHash("PGN/GOLD/SELF-RESERVATION/1")} << chain).GetHash();
}

// The signed message is the existing ticket assignment, anchored at the
// self-reservation identity, with the owner as its only accepted signer.
// The deadline is signed but not checked here: the hour is kept by the nodes.
inline bool VerifyGoldSelfReservation(const uint256& chain, const GoldChainRules& rules, const uint256& request,
    uint64_t range, const CScript& owner, const GoldClaimLease& lease, ScriptWorkBudget budget)
{
    if (!rules.SelfReservation() || chain.IsNull() || !lease.epoch || lease.issuer != owner) return false;
    const auto identity = GoldSelfReservationIdentity(chain);
    if (lease.epoch->identity != identity || lease.epoch->ordinal != range) return false;
    if (!FourCardsAllow(rules, lease.deadline, lease.generation[0])) return false;
    const GoldTicketAssignment assignment{request, range, lease.deadline, owner, lease.issuer, lease.generation};
    return VerifyGoldTicketAssignment(chain, identity, std::numeric_limits<uint64_t>::max(),
        std::span<const CScript>{&owner, 1}, assignment, lease.signature, budget);
}

// True when `range` is free and fewer than `width` free ranges lie between
// `first` and it. Ranges never reopen, so this only widens as the chain grows.
// Cost: at most width plus the closed ranges below `range` lookups.
template <typename Closed>
bool GoldRangeInSelfWindow(uint64_t first, uint64_t range, uint32_t width, Closed is_closed)
{
    if (!width || range < first || is_closed(range)) return false;
    uint64_t free_below{0};
    for (auto below = first; below < range; ++below) {
        if (!is_closed(below) && ++free_below >= width) return false;
    }
    return true;
}

// C7: the same window in O(1), from the number of ranges the chain has closed.
// While one plan is active from genesis, every claim was inside its window when it
// was made, so every closed range lies in [first, first + closed + width). That
// interval then holds exactly `width` free ranges: the window itself. The caller
// passes whether `range` is closed (one lookup).
inline bool GoldRangeInCountedSelfWindow(uint64_t first, uint64_t range, uint32_t width, uint64_t closed,
    bool range_closed)
{
    if (!width || range < first || range_closed) return false;
    const uint64_t span = closed + width;
    return span >= closed && range - first < span;
}

// One fact per Gold block of an issuer-free chain: the ranges its branch has closed
// so far, this block included. Keyed by the block, so undo only drops a key.
inline uint256 GoldSelfClosedCountKey(const uint256& chain, const uint256& block)
{
    HashWriter writer{TaggedHash("PGN/GOLD/SELF-CLOSED-COUNT/1")};
    return (writer << chain << block).GetHash();
}

inline uint256 EncodeGoldSelfClosedCount(uint64_t closed)
{
    std::array<unsigned char, 32> bytes{};
    bytes[0] = 1; // never null, whatever the count
    WriteLE64(bytes.data() + 1, closed);
    return uint256{bytes};
}

inline std::optional<uint64_t> DecodeGoldSelfClosedCount(const uint256& work)
{
    if (work.begin()[0] != 1) return {};
    const uint64_t closed = ReadLE64(work.begin() + 1);
    if (EncodeGoldSelfClosedCount(closed) != work) return {};
    return closed;
}

// Frontier rule (GoldChainRules::self_reach > 0): what a branch needs to bound a claim in O(1).
struct GoldSelfFrontier {
    uint64_t closed{0};          // ranges the Golds of the branch have closed
    std::optional<uint64_t> top; // the highest of them; none before the first Gold
    bool operator==(const GoldSelfFrontier&) const = default;
};

// True when `range` is free and at most `reach` above the highest range a Gold closed (before the
// first Gold: among the first `reach` ranges). A range at or below the top stays admitted for ever,
// so a Gold never invalidates the ticket another miner is computing. The caller passes whether
// `range` is closed (one lookup).
inline bool GoldRangeInReach(uint64_t first, uint64_t range, uint32_t reach, const GoldSelfFrontier& frontier,
    bool range_closed)
{
    if (!reach || range < first || range_closed) return false;
    if (!frontier.top) return range - first < reach;
    return range <= *frontier.top || range - *frontier.top <= reach;
}

// Where the ranges a node draws from begin: half a window below the top, so that the ranges searched
// without a Gold long ago leave the list and the free ranges above the top always enter it.
inline uint64_t GoldSelfDrawStart(uint64_t first, uint32_t width, const GoldSelfFrontier& frontier)
{
    const uint64_t below = width / 2;
    if (!frontier.top || *frontier.top < first || *frontier.top - first < below) return first;
    return *frontier.top - below + 1;
}

// The same fact as the closed count, one version later: the count and the top (stored plus one, zero: none).
inline uint256 EncodeGoldSelfFrontier(const GoldSelfFrontier& frontier)
{
    std::array<unsigned char, 32> bytes{};
    bytes[0] = 2;
    WriteLE64(bytes.data() + 1, frontier.closed);
    WriteLE64(bytes.data() + 9, frontier.top ? *frontier.top + 1 : 0);
    return uint256{bytes};
}

inline std::optional<GoldSelfFrontier> DecodeGoldSelfFrontier(const uint256& work)
{
    if (work.begin()[0] != 2) return {};
    const uint64_t above = ReadLE64(work.begin() + 9);
    GoldSelfFrontier frontier{ReadLE64(work.begin() + 1), above ? std::optional<uint64_t>{above - 1} : std::nullopt};
    // A top needs a closed range, a closed range has a top, and the top is never the last number.
    if (bool(frontier.closed) != bool(frontier.top) || EncodeGoldSelfFrontier(frontier) != work) return {};
    return frontier;
}

} // namespace pgn::core::compact_gold_audit
