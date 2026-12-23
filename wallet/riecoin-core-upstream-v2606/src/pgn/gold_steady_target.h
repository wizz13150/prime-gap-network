#pragma once
// Copyright (c) 2026 The PGN developers. MIT.
// Steady Gold target, private candidate. One ticket contains 250 T positions.
// Robert's count at merit 25 is 15,400 gaps in 2,557 tickets. One more merit divides the rate by 3.05.
// Six Golds per hour, rounded to the nearest tenth of merit. Recompute on each parent, without a timer.
// V4 keeps its four-hour decay and the two checks against the work proved by the Golds.
// Activation is separate and remains off.
#include <pgn/hourly_gold_target.h>
#include <pgn/hourly_target_quote.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <optional>
#include <span>
#include <vector>
namespace pgn::core::steady_gold {
using discussion::Integer;

inline constexpr int64_t Hour{3600}, Spacing{600}, Decay{4 * Hour}, Memory{6 * Decay}, Proof{6 * Hour};
inline constexpr size_t MaxBlocks{2000};      // At most this many blocks are read, however fast they came.
inline constexpr unsigned ObservedGaps{15400}, ObservedTickets{2557};
inline constexpr unsigned Reference{2500};   // Merit 25, in hundredths.

/** One block: the date of its parent and its own, the audited tickets it settles, and its target (Q16). */
struct Step {
    int64_t since, until;
    uint64_t tickets;
    uint32_t target_q16;
};

// Q64 rates are measured in gaps of merit 25 per ten minutes.
inline constexpr unsigned Q{64}, P{120};

/** (61 / 20)^(k / 100) in Q120. Retain the hundredths of historical targets. */
inline Integer RobertPower(unsigned k)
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

/** e^(-seconds / 4 h) in Q120. */
inline Integer Weight(int64_t seconds)
{
    static const auto table = [] {
        std::array<Integer, 24> t; // Up to 2^24 seconds; older is nothing.
        t[0] = Integer{"1329135691490255913353716995685152064"}; // floor(e^(-1/14400) x 2^120)
        for (size_t i = 1; i < t.size(); ++i) t[i] = (t[i - 1] * t[i - 1]) >> P;
        return t;
    }();
    if (seconds <= 0) return Integer{1} << P;
    if (seconds >> table.size()) return 0;
    Integer out = Integer{1} << P;
    for (size_t i = 0; i < table.size(); ++i) if (seconds >> i & 1) out = (out * table[i]) >> P;
    return out;
}

/** Rate of `weighted` tickets known over a weight `known`. */
inline Integer TicketRate(const Integer& weighted, const Integer& known)
{
    return known > 0 ? Integer{weighted * ObservedGaps * Spacing / (ObservedTickets * known)} : Integer{0};
}

/** Tenths of merit after the newest of `steps` (newest first, contiguous). */
inline unsigned Tenths(std::span<const Step> steps, unsigned minimum, unsigned maximum)
{
    if (steps.empty()) return minimum;
    const auto now = steps.front().until;
    const auto since = [](const Step& s) { return std::min(s.since, s.until - 1); }; // Dates may go back.
    const auto elapsed = now - since(steps.front());
    const auto recent = std::max(Hour, elapsed);

    Integer slow{}, slow_known{}, fast{}, fast_known{}, proved{}, proved_recent{};
    bool newest{true}, golds{true};
    for (const auto& s : steps) {
        const auto from = since(s), length = s.until - from;
        const Integer tickets = Integer{s.tickets} << Q;
        if (now - s.until <= Memory) {
            const Integer weight = Weight(now - s.until) - Weight(now - from);
            slow += tickets * weight / length;
            slow_known += weight;
        }
        if (const auto part = std::min(now, s.until) - std::max(now - recent, from); part > 0) {
            fast += tickets * part / length;
            fast_known += part;
        }
        // A Gold proves the work of its target.
        const auto merit = (uint64_t(s.target_q16) * 100 + 32768) / 65536;
        const Integer work = merit > Reference ? Integer{RobertPower(unsigned(merit - Reference)) >> (P - Q)} : Integer{1} << Q;
        if (newest || (golds && s.until > now - std::max(Proof, elapsed))) proved += work; else golds = false;
        if (newest || s.until > now - recent) proved_recent += work;
        newest = false;
    }
    proved = proved * Spacing / std::max(Proof, elapsed);
    proved_recent = proved_recent * Spacing / recent;
    const auto within = [](const Integer& rate, const Integer& reference, unsigned factor) {
        return std::clamp<Integer>(rate, reference / factor, reference * factor);
    };
    const Integer hour = within(TicketRate(fast, fast_known), proved_recent, 3);
    const Integer rate = within(within(TicketRate(slow, slow_known), proved, 2), hour, 2) << (P - Q);

    // The nearest tenth: the greatest one whose lower half step, M - 0.05, the rate still reaches.
    unsigned low = minimum, high = maximum;
    while (low < high) {
        const auto middle = low + (high - low + 1) / 2;
        if (RobertPower(middle * 10 - Reference - 5) <= rate) low = middle; else high = middle - 1;
    }
    return low;
}

/** Target of every block on top of `parent`. `tickets` counts the audited tickets of one block and may have no
 *  answer: the block is then held, never refused. A young chain reads what it has. */
template <typename Index, typename Tickets>
std::optional<discussion::HourlyTargetQuote> Quote(const Index& parent, uint32_t minimum_q16, uint32_t maximum_q16, Tickets&& tickets)
{
    const auto minimum = unsigned((uint64_t(minimum_q16) * 10 + 65535) / 65536);
    const auto maximum = unsigned(uint64_t(maximum_q16) * 10 / 65536);
    if (minimum <= Reference / 10 || maximum < minimum) return {};
    std::vector<Step> steps;
    const int64_t now = parent.GetBlockTime();
    for (const auto* block = &parent; block->nHeight > 0 && steps.size() < MaxBlocks; block = block->pprev) {
        if (!steps.empty() && now - block->GetBlockTime() > Memory) break;
        if (!block->pprev) return {};
        const std::optional<uint64_t> count = tickets(*block);
        if (!count) return {};
        steps.push_back({block->pprev->GetBlockTime(), block->GetBlockTime(), *count, block->nBits});
    }
    const auto merit = Tenths(steps, minimum, maximum);
    // The header and the proof carry the same Q16 threshold.
    const auto q16 = std::min(maximum_q16, uint32_t((uint64_t(merit) * 65536 + 9) / 10));
    const auto divisor = std::gcd(q16, 65536U);
    return discussion::HourlyTargetQuote{merit, q16, q16 / divisor, 65536U / divisor};
}
} // namespace pgn::core::steady_gold
