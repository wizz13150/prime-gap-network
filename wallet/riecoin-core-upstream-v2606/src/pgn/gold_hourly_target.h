// Copyright (c) 2026 The PGN developers. MIT.
// The Gold target of each UTC hour, from the tickets audited on one branch (Robert, 12 Nov 2026:
// six Golds an hour). Ported from f776000 (7 Dec 2026) with two changes:
//   - the hour is the hour of the PARENT block. Every block on top of one parent has the same target,
//     whenever it is found: a Gold found across an hour boundary keeps the target of its work;
//   - the target moves by half merits (27.5, 28, 28.5...): every target is exact in the header's Q16.
// That second change was a regression (Alex, 18 Dec 2026: "on fait que retablir la difficulte qu'il y avait"):
// 27.93 gave 27.5, so the target never left 27.5 on 551f12d3. From GoldChainRules.hourly_tenths_from on, the
// target is again rounded to the nearest tenth as in f776000 and in the C = 1 rule of 14 Nov 2026 (9a5a9d87,
// discussion::QuoteHourlyTarget): M = max(27.5, 24 + ln(30 x H) / ln 3, to 0.1), H the audited rate in T/s
// (with T audited tickets every ten minutes, 30 x H = 12.5 x T). The half merits judge the blocks before it.
#pragma once
#include <chain.h>
#include <pgn/hourly_gold_target.h>
#include <pgn/hourly_target_quote.h>
#include <algorithm>
#include <numeric>
#include <optional>
#include <span>
#include <vector>
namespace pgn::core::hourly_gold {
#define PGN_HOURLY_TENTHS 1 // Quote takes by_tenths (hourly_tenths_from).

/** One ticket of 250 T gives 12.5 gaps of merit 24, and three times fewer for each merit more. */
inline constexpr discussion::HourlyCalibration Model{24, 25, 2};
inline constexpr unsigned Step{5};      // Half a merit, in tenths.
inline constexpr int64_t Hour{3600};    // One hour, in seconds.
inline constexpr int64_t Ten{Hour / 6}; // Ten minutes.
inline constexpr int64_t Lead{Hour / 12}; // The window ends five minutes before the hour.

/** The audited tickets that one block adds to the chain, and the time since the block before it. */
struct Batch {
    int64_t since, until;
    uint64_t tickets;
};

/** Tenths of merit for `work` tickets in `blocks` windows of ten minutes: one Gold every ten minutes,
 *  rounded to the nearest tenth, exactly (no floating point). */
inline unsigned TenthsForWork(const discussion::Integer& work, const discussion::Integer& blocks, unsigned minimum)
{
    using discussion::Integer;
    using discussion::Power;
    const auto numerator = Power(work * Model.frequency_numerator, 20);
    const auto denominator = Power(blocks * Model.frequency_denominator, 20);
    const auto below_midpoint = [&](unsigned tenth) {
        const int exponent = int(2 * tenth + 1) - 20 * Model.reference_merit;
        Integer left = numerator, right = denominator;
        if (exponent >= 0) right *= Power(3, unsigned(exponent)); else left *= Power(3, unsigned(-exponent));
        return left < right; // Equality is impossible: the powers of 3 differ mod 20.
    };
    unsigned lo = minimum, hi = minimum;
    while (!below_midpoint(hi)) hi *= 2;
    while (lo < hi) { const auto mid = lo + (hi - lo) / 2; if (below_midpoint(mid)) hi = mid; else lo = mid + 1; }
    return lo;
}

/** Target of the hour, in tenths, from the batches of the six blocks of ten minutes that end five
 *  minutes before it, the newest weighing six times the oldest. The chain learns of audited tickets
 *  only with each block, so a batch counts as steady work since the block before it. No answer
 *  with less than ten known minutes. */
inline std::optional<unsigned> Target(int64_t hour, std::span<const Batch> batches, unsigned minimum)
{
    const auto end = hour - Lead, start = end - 6 * Ten;
    const auto weight = [&](int64_t since, int64_t until) {
        int64_t sum{};
        for (int64_t block = 0; block < 6; ++block)
            sum += (block + 1) * std::max<int64_t>(0, std::min(until, start + (block + 1) * Ten) - std::max(since, start + block * Ten));
        return sum;
    };
    if (batches.empty()) return {};
    discussion::Integer work{};
    auto first = batches.front().since, last = batches.front().until;
    for (const auto& [since, until, tickets] : batches) {
        const auto from = std::min(since, until - 1); // Dates may go back by a few seconds.
        work += (discussion::Integer{tickets} * weight(from, until) << 32) / (until - from);
        first = std::min(first, from);
        last = std::max(last, until);
    }
    const discussion::Integer known{weight(first, last)};
    if (known < Ten) return {};
    return work > 0 ? TenthsForWork(work * Ten, known << 32, minimum) : minimum;
}

/** Minimum target in tenths: the controller's minimum (27.5 on the testnet), rounded up to half a merit. */
inline unsigned MinimumTenths(uint32_t minimum_q16) { return unsigned((uint64_t(minimum_q16) * 10 + 65535) / 65536 + Step - 1) / Step * Step; }

/** Half merits from the minimum, at most the chain's maximum. A half merit is exact in Q16 (32768). */
inline std::optional<discussion::HourlyTargetQuote> QuoteTenths(unsigned tenths, uint32_t minimum_q16, uint32_t maximum_q16)
{
    const auto minimum = MinimumTenths(minimum_q16);
    const auto top = unsigned(uint64_t(maximum_q16) * 10 / 65536) / Step * Step;
    if (!minimum || top < minimum) return {};
    tenths = std::clamp(tenths / Step * Step, minimum, top);
    const auto divisor = std::gcd(tenths, 10U);
    return discussion::HourlyTargetQuote{tenths, uint32_t(uint64_t(tenths) * 65536 / 10), tenths / divisor, 10U / divisor};
}

/** Target of every block on top of `parent`. `tickets` counts the audited tickets of one block and may
 *  have no answer (the block is then held, never refused). A chain younger than the window, or a window
 *  without known work, takes the minimum: the chain never stops. */
template <typename Tickets>
std::optional<discussion::HourlyTargetQuote> Quote(const CBlockIndex& parent, uint32_t minimum_q16, uint32_t maximum_q16,
    Tickets&& tickets, bool by_tenths)
{
    const auto time = parent.GetBlockTime();
    const auto hour = time - time % Hour, end = hour - Lead, start = end - 6 * Ten;
    std::vector<Batch> batches;
    const auto* block = &parent;
    for (; block->nHeight > 0 && block->GetBlockTime() > start; block = block->pprev) {
        if (!block->pprev) return {};
        if (block->GetBlockTime() > end) continue;
        const std::optional<uint64_t> count = tickets(*block);
        if (!count) return {};
        batches.push_back({block->pprev->GetBlockTime(), block->GetBlockTime(), *count});
    }
    const auto minimum = MinimumTenths(minimum_q16);
    const auto target = block->nHeight > 0 ? Target(hour, batches, minimum) : std::nullopt;
    // By tenths: f776000's quote, the exact fraction (27.6 = 138/5) and the header rounded up in Q16.
    if (by_tenths) return discussion::QuoteHourlyTarget(target.value_or(minimum), maximum_q16);
    return QuoteTenths(target.value_or(minimum), minimum_q16, maximum_q16);
}
} // namespace pgn::core::hourly_gold
