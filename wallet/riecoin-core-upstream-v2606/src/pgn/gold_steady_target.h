#pragma once
// Copyright (c) 2026 The PGN developers. MIT.
// The steady Gold target ("version 4", 21 Dec 2026): Robert's rule, six Golds an hour from the audited tickets,
// M = max(27.5, 24 + ln(C x H) / ln 3), with three changes:
//   - H is read over the last hours, a ticket weighing e^(-age / 4 h), and M follows at every block by 0.01;
//   - the Golds check the tickets: H stays within 1/2 to 2 times the rate that the Golds of six hours prove, then
//     within 1/2 to 2 times the rate of the last hour, itself within 1/3 to 3 times what its Golds prove;
//   - C = 36.9, measured on the 648 first blocks of 551f12d3 (30 before: a Gold every 8 minutes, not 10).
// The target depends on the parent's branch only. Integers only: every node finds the same target, bit for bit.
// Not active on any chain (GoldChainRules.steady_target_from is 0) until Robert and Alex choose it and a bench wins.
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
inline constexpr unsigned CalibrationTenths{369}; // C = 36.9.
inline constexpr unsigned TicketT{250};       // Positions of one ticket, in T.
inline constexpr unsigned Reference{2400};    // Merit 24, in hundredths.

/** One block: the date of its parent and its own, the audited tickets it settles, and its target (Q16). */
struct Step {
    int64_t since, until;
    uint64_t tickets;
    uint32_t target_q16;
};

// Rates are Q64 multiples of "one gap of merit 24 every ten minutes": 3^(M - 24) is the rate that M asks for.
inline constexpr unsigned Q{64}, P{120};

/** 3^(k / 200) in Q120, k >= 0: half hundredths of merit. */
inline Integer Power3(unsigned k)
{
    static const auto table = [] {
        std::array<Integer, 200> t;
        const Integer root{"1336549617486867559124902899715623471"}; // floor(3^(1/200) x 2^120)
        t[0] = Integer{1} << P;
        for (size_t i = 1; i < t.size(); ++i) t[i] = (t[i - 1] * root) >> P;
        return t;
    }();
    return table[k % 200] * discussion::Power(3, k / 200);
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
    return known > 0 ? Integer{weighted * CalibrationTenths * TicketT / (10 * known)} : Integer{0};
}

/** Hundredths of merit after the newest of `steps` (newest first, contiguous). */
inline unsigned Hundredths(std::span<const Step> steps, unsigned minimum, unsigned maximum)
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
        const Integer work = merit > Reference ? Integer{Power3(unsigned(merit - Reference) * 2) >> (P - Q)} : Integer{1} << Q;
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

    // The nearest hundredth: the greatest one whose lower half step, M - 0.005, the rate still reaches.
    unsigned low = minimum, high = maximum;
    while (low < high) {
        const auto middle = low + (high - low + 1) / 2;
        if (Power3((middle - Reference) * 2 - 1) <= rate) low = middle; else high = middle - 1;
    }
    return low;
}

/** Target of every block on top of `parent`. `tickets` counts the audited tickets of one block and may have no
 *  answer: the block is then held, never refused. A young chain reads what it has. */
template <typename Index, typename Tickets>
std::optional<discussion::HourlyTargetQuote> Quote(const Index& parent, uint32_t minimum_q16, uint32_t maximum_q16, Tickets&& tickets)
{
    const auto minimum = unsigned((uint64_t(minimum_q16) * 100 + 65535) / 65536);
    const auto maximum = unsigned(uint64_t(maximum_q16) * 100 / 65536);
    if (minimum <= Reference || maximum < minimum) return {};
    std::vector<Step> steps;
    const int64_t now = parent.GetBlockTime();
    for (const auto* block = &parent; block->nHeight > 0 && steps.size() < MaxBlocks; block = block->pprev) {
        if (!steps.empty() && now - block->GetBlockTime() > Memory) break;
        if (!block->pprev) return {};
        const std::optional<uint64_t> count = tickets(*block);
        if (!count) return {};
        steps.push_back({block->pprev->GetBlockTime(), block->GetBlockTime(), *count, block->nBits});
    }
    const auto merit = Hundredths(steps, minimum, maximum);
    // The header and the proof carry the same Q16 threshold.
    const auto q16 = std::min(maximum_q16, uint32_t((uint64_t(merit) * 65536 + 99) / 100));
    const auto divisor = std::gcd(q16, 65536U);
    return discussion::HourlyTargetQuote{merit / 10, q16, q16 / divisor, 65536U / divisor};
}
} // namespace pgn::core::steady_gold
