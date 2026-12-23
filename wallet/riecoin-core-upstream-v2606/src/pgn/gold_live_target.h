#pragma once
// Copyright (c) 2026 The PGN developers. MIT.
// The Gold target follows the live strength of the network (Robert, Ben and Alex, 23 Dec 2026): six Golds an hour.
// Robert's count at merit 25 is 15,400 gaps in 2,557 tickets; one more merit divides the rate by 3.05.
// The strength is read on a ten-minute grid, before the start of the ten minutes of block A: the tickets of the last
// hour, the most recent ten minutes counting the most, or half of the work its Golds prove when that is more (a miner
// cannot hide its tickets and keep an easy target).
// A ticket that starts more than thirty minutes after A gets one merit less per ten more minutes: a big miner that
// leaves never stops the chain. The caller grants it only while no block came after A.
// Pure function of the headers and of the tickets each block settles. gold_live_target.py is the same, bit for bit.
#include <pgn/hourly_gold_target.h>
#include <pgn/hourly_target_quote.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <optional>
#include <span>
#include <vector>
namespace pgn::core::live_gold {
using discussion::Integer;

inline constexpr int64_t Grid{600}, Window{3600}, NetAfter{1800}, NetTenth{60};
inline constexpr std::array<unsigned, 6> Slices{32, 16, 8, 4, 2, 1}; // The last ten minutes first.
inline constexpr size_t MaxBlocks{2000};                             // Core's own spacing allows far fewer in an hour.
inline constexpr unsigned ObservedGaps{15400}, ObservedTickets{2557};
inline constexpr unsigned Reference{2500};                           // Merit 25, in hundredths.
inline constexpr unsigned Q{64}, P{120};

/** One block: the date of its parent and its own, the audited tickets it settles, the target its Gold proves (Q16). */
struct Step {
    int64_t since, until;
    uint64_t tickets;
    uint32_t target_q16;
};

/** (61 / 20)^(k / 100) in Q120. */
inline Integer Power(unsigned k)
{
    static const auto table = [] {
        std::array<Integer, 100> t;
        const Integer root{"1344133725530590546898625815436336401"}; // floor((61/20)^(1/100) x 2^120)
        t[0] = Integer{1} << P;
        for (size_t i = 1; i < t.size(); ++i) t[i] = (t[i - 1] * root) >> P;
        return t;
    }();
    return (table[k % 100] * discussion::Power(61, k / 100)) / discussion::Power(20, k / 100);
}

/** Tenths of merit read from `steps` (newest first, contiguous; the newest is block A). */
inline unsigned Tenths(std::span<const Step> steps, unsigned minimum, unsigned maximum)
{
    if (steps.empty() || steps.front().until < Grid) return minimum;
    const auto end = steps.front().until / Grid * Grid;
    Integer tickets{}, proved{};
    int64_t known{};
    for (const auto& s : steps) {
        const auto from = std::min(s.since, s.until - 1); // Dates may go back.
        for (size_t i = 0; i < Slices.size(); ++i) {
            const auto part = std::min(s.until, end - int64_t(i) * Grid) - std::max(from, end - int64_t(i + 1) * Grid);
            if (part <= 0) continue;
            tickets += (Integer{s.tickets} << Q) * Slices[i] * part / (s.until - from);
            known += Slices[i] * part;
        }
        if (s.until <= end && s.until > end - Window) {
            const auto merit = (uint64_t(s.target_q16) * 100 + 32768) / 65536;
            proved += merit > Reference ? Integer{Power(unsigned(merit - Reference)) >> (P - Q)} : Integer{1} << Q;
        }
    }
    // Both in gaps of merit 25 per ten minutes. The Golds count for half: six slices of ten minutes, twice.
    const Integer declared = known > 0 ? Integer{tickets * ObservedGaps * Grid / (Integer{ObservedTickets} * known)} : Integer{0};
    const Integer rate = std::max<Integer>(declared, proved / (2 * Window / Grid)) << (P - Q);
    // The nearest tenth: the greatest one whose lower half step, M - 0.05, the rate still reaches.
    unsigned low = minimum, high = maximum;
    while (low < high) {
        const auto middle = low + (high - low + 1) / 2;
        if (Power(middle * 10 - Reference - 5) <= rate) low = middle; else high = middle - 1;
    }
    return low;
}

/** Tenths given back to a ticket that starts `waited` seconds after block A. */
constexpr unsigned Relief(int64_t waited)
{
    return waited > NetAfter ? unsigned(std::min<int64_t>((waited - NetAfter) / NetTenth, 1 << 20)) : 0U;
}

/** Target of a ticket that started at `start` on top of block `a`. `newest`: no block of the branch comes after `a`.
 *  `tickets` counts the audited tickets one block settles and may have no answer: the block is then held, never refused.
 *  A young chain reads what it has. */
template <typename Index, typename Tickets>
std::optional<discussion::HourlyTargetQuote> Quote(const Index& a, int64_t start, bool newest, uint32_t minimum_q16,
                                                   uint32_t maximum_q16, Tickets&& tickets)
{
    const auto minimum = unsigned((uint64_t(minimum_q16) * 10 + 65535) / 65536);
    const auto maximum = unsigned(uint64_t(maximum_q16) * 10 / 65536);
    if (minimum <= Reference / 10 || maximum < minimum) return {};
    std::vector<Step> steps;
    const int64_t end = a.GetBlockTime() / Grid * Grid;
    for (const auto* block = &a; block->nHeight > 0 && steps.size() < MaxBlocks; block = block->pprev) {
        if (!steps.empty() && block->GetBlockTime() <= end - Window) break;
        if (!block->pprev) return {};
        const std::optional<uint64_t> count = tickets(*block);
        if (!count) return {};
        steps.push_back({block->pprev->GetBlockTime(), block->GetBlockTime(), *count, block->nBits});
    }
    auto merit = Tenths(steps, minimum, maximum);
    if (newest) merit -= std::min(merit - minimum, Relief(start - a.GetBlockTime()));
    // The header and the proof carry the same Q16 threshold.
    const auto q16 = std::min(maximum_q16, uint32_t((uint64_t(merit) * 65536 + 9) / 10));
    const auto divisor = std::gcd(q16, 65536U);
    return discussion::HourlyTargetQuote{merit, q16, q16 / divisor, 65536U / divisor};
}
} // namespace pgn::core::live_gold
