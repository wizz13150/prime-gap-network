#pragma once
// Copyright (c) 2026 The PGN developers. MIT.
// Steady Gold target (Robert's count, Alex, 24 Dec 2026): six Golds an hour, to the hundredth of merit.
// One ticket contains 250 T positions. Robert counted 15,400 gaps of merit 25 or more in 2,557 tickets, and one more
// merit divides the rate by 3.05. With T audited tickets every ten minutes:
//     M = max(27.5, 25 + ln(T x 15400 / 2557) / ln 3.05), to the nearest 0.01.
// T is what the blocks of the last hour took, at the times of the blocks: no signed time, no card, no owner, so a new
// wallet or a false start time changes nothing in it. A block takes tickets that were computed since the block before
// it, so they count evenly over that time. Recomputed on each parent, from its branch alone: every node gets the same
// integer, whenever the next block is found. No memory beyond the window.
#include <pgn/hourly_target_quote.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <optional>
#include <span>
#include <vector>
#include <pgn/hourly_gold_target.h>
namespace pgn::core::steady_gold {
using discussion::Integer;

inline constexpr int64_t Window{3600}, Spacing{600}; // The last hour; one Gold every ten minutes.
// What the two audits of a ticket take, and the time read. On the chain, blocks 996 to 1061, they took 40 s to 5 min, most
// of them two to three. With such times, falls of 0.3 or more after 8.7 % of the blocks today, 1.3 % over one hour, 0.1 %
// over two, for the same six Golds an hour.
inline constexpr int64_t AuditTime{180}, SettledWindow{7200};
// The dates of blocks are those their miners write. A block dated long before it was found, then an honest one: the time
// they skipped stays in the window and the tickets that fill it fall out of it. What lies just before such a window went
// three times faster than the window itself, or more: it is then read as well, up to four hours. (Simulated, half of the
// network dating its blocks as early as it can: +90 % for it without this, +22 % with it, +161 % under the count of one
// hour. At twice, two thirds of the network leaving would read the same way and keep the target high for two hours more.)
inline constexpr int64_t WidestWindow{2 * SettledWindow}, FarFaster{3};
inline constexpr unsigned ObservedGaps{15400}, ObservedTickets{2557};
inline constexpr unsigned Reference{2500};   // Merit 25, in hundredths.
inline constexpr unsigned P{120};

/** One block: the date of its parent and its own, and the audited tickets it takes. */
struct Step {
    int64_t since, until;
    uint64_t tickets;
};

/** (61 / 20)^(k / 100) in Q120. */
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

/** The nearest hundredth of merit to `rate`, the gaps of merit 25 every ten minutes in Q60: the greatest M whose lower
 *  half step, M - 0.005, the rate still reaches. */
inline unsigned Nearest(Integer rate, unsigned minimum, unsigned maximum)
{
    rate *= rate;
    unsigned low = minimum, high = maximum;
    while (low < high) {
        const auto middle = low + (high - low + 1) / 2;
        if (RobertPower(2 * (middle - Reference) - 1) <= rate) low = middle; else high = middle - 1;
    }
    return low;
}

/** Hundredths of merit after the newest of `steps` (newest first, contiguous). */
inline unsigned Hundredths(std::span<const Step> steps, unsigned minimum, unsigned maximum)
{
    if (steps.empty()) return minimum;
    const auto now = steps.front().until, start = now - Window;
    Integer tickets{}; // Q60
    auto oldest = now;
    for (const auto& s : steps) {
        const auto from = std::min(s.since, s.until - 1); // Dates may go back by a few seconds.
        oldest = std::min(oldest, from);
        if (const auto part = std::min(now, s.until) - std::max(start, from); part > 0)
            tickets += (Integer{s.tickets} * part << (P / 2)) / (s.until - from);
    }
    // A chain younger than the window is read over what it has, ten minutes at least.
    const auto known = std::max(Spacing, std::min(Window, now - oldest));
    return Nearest(tickets * ObservedGaps * Spacing / (Integer{ObservedTickets} * known), minimum, maximum);
}

/** Audited tickets and the seconds they were computed in. */
struct SettledCount {
    Integer tickets{};
    int64_t seconds{};
    bool FasterThan(const SettledCount& other) const { return tickets * other.seconds > other.tickets * seconds; }
};

/** What the blocks up to `parent` say, each ticket counted over the time it was computed in (25 Dec 2026).
 *  An audit starts on a block that came after the ticket. Every ticket a block takes was therefore finished before the
 *  last block that is older than it by the time of the audits: its mark. After a long wait the first block takes a few
 *  tickets only and the next ones the others; divided by the time of the blocks that take them, the rate falls by half
 *  and jumps back (27.61 instead of 28.35 at block 998). Divided by the time between two marks, it does not move.
 *  Nobody works before the first block of a chain but on its first tickets: the genesis, often dated days earlier, counts
 *  as ten minutes before it. Otherwise those days held a new chain at its floor for two hours (bench, 27 Dec 2026).
 *  The window is SettledWindow, read up to WidestWindow when what lies just before it went FarFaster. */
template <typename Index, typename Tickets>
std::optional<SettledCount> Settle(const Index& parent, Tickets&& tickets)
{
    const Index* mark = &parent;
    int64_t after{}; // When the block after the mark came.
    const auto back = [&] { after = mark->GetBlockTime(); mark = mark->pprev; };
    const auto marked = [&](const Index& block) { // From the newest block down: the mark only goes back.
        if (block.pprev && mark->nHeight >= block.nHeight) back();
        while (mark->pprev && mark->GetBlockTime() > block.GetBlockTime() - AuditTime) back();
        return mark->pprev ? mark->GetBlockTime() : std::max(mark->GetBlockTime(), after - Spacing);
    };
    const auto until = marked(parent);
    SettledCount count;
    std::optional<SettledCount> window, fastest; // The last two hours; the same or a wider one.
    for (const auto* block = &parent; block->pprev && count.seconds < WidestWindow; block = block->pprev) {
        const std::optional<uint64_t> found = tickets(*block);
        if (!found) return {};
        count.tickets += *found;
        count.seconds = until - marked(*block->pprev);
        if (count.seconds < SettledWindow) continue;
        if (!window) window = fastest = count;
        const SettledCount before{count.tickets - window->tickets, FarFaster * (count.seconds - window->seconds)};
        if (!window->FasterThan(before) && count.FasterThan(*fastest)) fastest = count;
    }
    return fastest ? fastest : count;
}

/** The least and the greatest merit of the chain, in hundredths. */
struct Bounds {
    unsigned minimum, maximum;
};
inline std::optional<Bounds> BoundsOf(uint32_t minimum_q16, uint32_t maximum_q16)
{
    const Bounds bounds{unsigned((uint64_t(minimum_q16) * 100 + 65535) / 65536), unsigned(uint64_t(maximum_q16) * 100 / 65536)};
    if (bounds.minimum <= Reference || bounds.maximum < bounds.minimum) return {};
    return bounds;
}

/** Hundredths of merit for `count`. `waited`: seconds without a block that count as well (TicketStart). */
inline unsigned SettledHundredths(const SettledCount& count, int64_t waited, Bounds bounds)
{
    const Integer seconds = Integer{std::max(Spacing, count.seconds)} + waited;
    return Nearest((count.tickets * ObservedGaps * Spacing << (P / 2)) / (Integer{ObservedTickets} * seconds), bounds.minimum, bounds.maximum);
}

/** The header and the proof carry the same Q16 threshold. */
inline discussion::HourlyTargetQuote Written(unsigned merit, uint32_t maximum_q16)
{
    const auto q16 = std::min(maximum_q16, uint32_t((uint64_t(merit) * 65536 + 99) / 100));
    const auto divisor = std::gcd(q16, 65536U);
    return {merit / 10, q16, q16 / divisor, 65536U / divisor};
}

/** Target of every block on top of `parent`. `tickets` counts the audited tickets of one block and may have no
 *  answer: the block is then held, never refused. */
template <typename Index, typename Tickets>
std::optional<discussion::HourlyTargetQuote> Quote(const Index& parent, uint32_t minimum_q16, uint32_t maximum_q16, Tickets&& tickets)
{
    const auto bounds = BoundsOf(minimum_q16, maximum_q16);
    if (!bounds) return {};
    std::vector<Step> steps;
    const int64_t start = parent.GetBlockTime() - Window;
    for (const auto* block = &parent; block->nHeight > 0 && block->GetBlockTime() > start; block = block->pprev) {
        if (!block->pprev) return {};
        const std::optional<uint64_t> count = tickets(*block);
        if (!count) return {};
        steps.push_back({block->pprev->GetBlockTime(), block->GetBlockTime(), *count});
    }
    return Written(Hundredths(steps, bounds->minimum, bounds->maximum), maximum_q16);
}

/** The same with each ticket over its own time, and the wait of the ticket it judges (none for a block header). */
template <typename Index, typename Tickets>
std::optional<discussion::HourlyTargetQuote> SettledQuote(const Index& parent, uint32_t minimum_q16, uint32_t maximum_q16,
    Tickets&& tickets, int64_t waited = 0)
{
    const auto bounds = BoundsOf(minimum_q16, maximum_q16);
    const auto count = bounds ? Settle(parent, tickets) : std::nullopt;
    if (!count) return {};
    return Written(SettledHundredths(*count, waited, *bounds), maximum_q16);
}
} // namespace pgn::core::steady_gold
