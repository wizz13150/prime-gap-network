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

} // namespace pgn::core::compact_gold_audit
