// Copyright (c) 2026 The PGN developers. MIT.
// The gaps a report asks the chain to pay, carried by the report itself: every node finds them again alone, and the
// miner has nothing to send afterwards (Alex, 24 Dec 2026: a payment is made to an address, a miner claims nothing).
#pragma once

#include <pgn/gap_verification.h>
#include <pgn/native_compact_gold_counts.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace pgn::core::compact_gold_audit {

struct PayableGap {
    uint64_t offset{}; // of the lower prime, from the start of the ticket
    uint16_t half{};   // half of the gap
    constexpr bool operator==(const PayableGap&) const = default;
};
using PayableGaps = std::vector<PayableGap>;

// As many as the engine keeps in its list of best gaps. A ticket has about ten at the lowest target.
inline constexpr size_t MaximumPayableGaps{100};
inline constexpr size_t PayableGapBytes{8}; // offset on six bytes, half on two, little endian

// Count on one byte, then the gaps by growing lower prime. One encoding only for a list.
inline std::optional<std::vector<uint8_t>> EncodePayableGaps(const PayableGaps& gaps)
{
    if (gaps.size() > MaximumPayableGaps) return {};
    std::vector<uint8_t> wire{static_cast<uint8_t>(gaps.size())};
    for (size_t i = 0; i < gaps.size(); ++i) {
        const auto& gap = gaps[i];
        if (gap.offset >> 48 || !gap.half || (i && gap.offset <= gaps[i - 1].offset)) return {};
        for (int byte = 0; byte < 6; ++byte) wire.push_back(static_cast<uint8_t>(gap.offset >> (8 * byte)));
        for (int byte = 0; byte < 2; ++byte) wire.push_back(static_cast<uint8_t>(gap.half >> (8 * byte)));
    }
    return wire;
}

inline std::optional<PayableGaps> DecodePayableGaps(std::span<const uint8_t> wire)
{
    if (wire.empty() || wire[0] > MaximumPayableGaps || wire.size() != 1 + wire[0] * PayableGapBytes) return {};
    PayableGaps gaps(wire[0]);
    for (size_t i = 0; i < gaps.size(); ++i) {
        const auto row = wire.subspan(1 + i * PayableGapBytes, PayableGapBytes);
        for (int byte = 6; byte-- > 0;) gaps[i].offset = gaps[i].offset << 8 | row[byte];
        gaps[i].half = static_cast<uint16_t>(row[6] | row[7] << 8);
        if (!gaps[i].half || (i && gaps[i].offset <= gaps[i - 1].offset)) return {};
    }
    return gaps;
}

// It takes the first unused leaf of the tree of the 100 points: the root the owner signs, and the auditors open, then
// commits the list. No other signed field, no other receipt.
inline Hash PayableGapsLeaf(std::span<const uint8_t> wire)
{
    auto writer = detail::Domain("PGN/GOLD/PAYABLE-GAPS/1");
    writer.Write(wire.data(), wire.size());
    return detail::Final(writer);
}

// True when every gap starts in the ticket and is a real one: two primes, and no prime between them. A true gap too
// small to be paid does no harm here. The first false one ends the check, so a false list costs next to nothing.
inline bool VerifyPayableGaps(const PayableGaps& gaps, const Integer& start, const Integer& width)
{
    return gaps.size() <= MaximumPayableGaps && std::ranges::all_of(gaps, [&](const PayableGap& gap) {
        return gap.offset < width && verifyConsecutiveGap(start + gap.offset, Integer{gap.half} * 2,
                                                          131070).verdict == GapVerdict::Verified;
    });
}

} // namespace pgn::core::compact_gold_audit
