// Copyright (c) 2026 The PGN developers. MIT.
// The hourly Gold target (gold_hourly_target.h) against Alex's rule (18 Dec 2026, his chart "Difficulte Gold et
// puissance du reseau"): M = max(27.5, 24 + ln(30 x H) / ln 3, rounded to 0.1), H in T positions/s. The quote by tenths
// is f776000's (discussion::QuoteHourlyTarget), restored after 5ac85df7 floored it to the half merit; on 551f12d3 it
// applies to every block whose parent's median time past is at least 1797624000 (18 Dec 2026 20:00 UTC).
#include <pgn/gold_hourly_target.h>
#include <pgn/gold_chain_rules.h>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <string_view>

#ifndef PGN_HOURLY_TENTHS // The header before the restoration: one rounding, down to the half merit.
namespace pgn::core::hourly_gold {
template <typename Tickets>
auto Quote(const CBlockIndex& parent, uint32_t minimum, uint32_t maximum, Tickets&& tickets, bool)
{
    return Quote(parent, minimum, maximum, tickets);
}
} // namespace pgn::core::hourly_gold
#endif

namespace {
using namespace pgn::core::hourly_gold;
using pgn::discussion::Integer;

int failures{};
void Need(bool ok, const char* what)
{
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
}

constexpr uint32_t Minimum{55U * 32768U}; // 27.5, the testnet's controller minimum.
constexpr uint32_t Maximum{64U * 65536U};

/** The target applied for a steady audited rate of `numerator / denominator` T positions/s: T audited tickets every
 *  ten minutes, T = H x 1e12 x 600 / 2.5e14 = 12 H / 5. */
std::optional<pgn::discussion::HourlyTargetQuote> Applied(uint64_t numerator, uint64_t denominator, bool by_tenths)
{
    const auto tenths = TenthsForWork(Integer{12 * numerator}, Integer{5 * denominator}, MinimumTenths(Minimum));
#ifdef PGN_HOURLY_TENTHS
    if (by_tenths) return pgn::discussion::QuoteHourlyTarget(tenths, Maximum); // As Quote does.
#endif
    return QuoteTenths(tenths, Minimum, Maximum);
}

struct Point {
    const char* name;
    uint64_t numerator, denominator;
    unsigned tenths;
};
// Alex's table (H in T positions/s, merit), then ten more rates computed apart (Python, floating point, every one
// at least 0.014 tenth away from a rounding boundary).
constexpr Point Points[]{
    {"1.56 T", 39, 25, 275}, {"2 T", 2, 1, 277}, {"3 T", 3, 1, 281}, {"5 T", 5, 1, 286}, {"10 T", 10, 1, 292},
    {"20 T", 20, 1, 298}, {"50 T", 50, 1, 307}, {"100 T", 100, 1, 313}, {"1 P", 1000, 1, 334}, {"5 P", 5000, 1, 348},
    {"0.5 T", 1, 2, 275}, {"1 T", 1, 1, 275}, {"1.5 T", 3, 2, 275}, {"1.65 T", 33, 20, 276}, {"2.5 T", 5, 2, 279},
    {"4 T", 4, 1, 284}, {"7 T", 7, 1, 289}, {"30 T", 30, 1, 302}, {"200 T", 200, 1, 319}, {"2 P", 2000, 1, 340},
};

/** A branch older than the window of hour `hour`: one block at its start, one block every ten minutes of the window,
 *  `padding` blocks at `padding_time` after the window (never counted), and the parent in that hour. With ten of
 *  them, the parent's median time past is `padding_time`. Every block carries `tickets` audited tickets. */
constexpr int64_t H{1797609600}; // 18 Dec 2026 15:00 UTC.
struct Branch {
    std::deque<CBlockIndex> blocks;
    uint64_t tickets;
    explicit Branch(uint64_t per_block, int64_t hour = H, int padding = 0, int64_t padding_time = 0) : tickets{per_block}
    {
        const auto add = [&](int64_t time) {
            auto& block = blocks.emplace_back();
            block.nHeight = int(blocks.size()) - 1;
            block.nTime = uint32_t(time);
            block.pprev = blocks.size() > 1 ? &blocks[blocks.size() - 2] : nullptr;
        };
        const auto start = hour - Lead - 6 * Ten;
        add(start - Ten); // Genesis.
        add(start);
        for (int k = 1; k <= 6; ++k) add(start + k * Ten);
        for (int k = 0; k < padding; ++k) add(padding_time);
        add(hour + 60); // The parent, in the hour: after the window, never counted.
    }
    const CBlockIndex& Parent() const { return blocks.back(); }
    auto Quote(bool by_tenths) const
    {
        return pgn::core::hourly_gold::Quote(blocks.back(), Minimum, Maximum,
            [&](const CBlockIndex&) { return std::optional{tickets}; }, by_tenths);
    }
};
} // namespace

int main()
{
    // 1. Alex's twenty control points: the applied target, its exact proof fraction and its header.
    for (const auto& point : Points) {
        const auto quote = Applied(point.numerator, point.denominator, true);
        const auto divisor = std::gcd(point.tenths, 10U);
        Need(quote && quote->target_tenths == point.tenths && quote->proof_numerator == point.tenths / divisor &&
                 quote->proof_denominator == 10 / divisor &&
                 uint64_t(quote->header_q16) * 10 >= uint64_t(point.tenths) * 65536 &&
                 (uint64_t(quote->header_q16) - 1) * 10 < uint64_t(point.tenths) * 65536,
             point.name);
    }

    // 2. Through the hour's window: 6 audited tickets every ten minutes = 2.5 T/s, 27.93 -> 27.9 (138/5 is 27.6).
    const Branch six{6};
    const auto tenth = six.Quote(true);
    Need(tenth && tenth->target_tenths == 279 && tenth->proof_numerator == 279 && tenth->proof_denominator == 10 &&
             tenth->header_q16 == 1828455,
         "6 tickets every ten minutes give 27.9, header 27.9 x 65536 rounded up");
    // Before the activation, the old rounding, bit for bit: 27.93 gave 27.5.
    const auto half = six.Quote(false);
    Need(half && half->target_tenths == 275 && half->header_q16 == Minimum && half->proof_numerator == 55 &&
             half->proof_denominator == 2,
         "before the activation, 27.93 still gives 27.5: no accepted block changes");
    Need(Branch{21}.Quote(false)->target_tenths == 290 && Branch{21}.Quote(false)->header_q16 == 29U * 65536U,
         "before the activation, 29.07 gives 29.0 and its exact header");
    Need(Branch{0}.Quote(true)->target_tenths == 275, "a window without work keeps 27.5");

#ifdef PGN_HOURLY_TENTHS
    // 3. The activation on 551f12d3: the parent's median time past, as for the hourly target itself (hourly_target_from).
    const auto& colour = pgn::core::ColourGoldRules;
    Need(colour.hourly_tenths_from == 1797624000 && pgn::core::HourlyTenthsFrom551f12d3 == 1797624000,
         "551f12d3: tenths from 18 Dec 2026 20:00 UTC");
    for (const auto& entry : pgn::core::GoldChainRuleTable)
        Need(entry.genesis == std::string_view{"551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"}
                 ? entry.rules.hourly_tenths_from == pgn::core::HourlyTenthsFrom551f12d3
                 : entry.rules.hourly_tenths_from == 0,
             "only 551f12d3 rounds by tenths");
    // The boundary: the hour of 20:00 UTC, 6 audited tickets every ten minutes (27.93), the parent's median time past
    // one second before, then exactly at, then after the activation.
    constexpr int64_t From{1797624000};
    for (const int64_t mtp : {From - 240, From - 1, From, From + 1}) { // After the window (19:55): never counted.
        const Branch boundary{6, From, 10, mtp};
        Need(boundary.Parent().GetMedianTimePast() == mtp, "the parent's median time past is the padding's time");
        const bool active = pgn::core::HourlyTenthsActive(colour, boundary.Parent().GetMedianTimePast());
        const auto quote = boundary.Quote(active);
        if (mtp < From) {
            Need(!active && quote && quote->target_tenths == 275 && quote->header_q16 == Minimum &&
                     quote->proof_numerator == 55 && quote->proof_denominator == 2,
                 "a parent before 20:00 UTC keeps 27.5, header and proof bit for bit");
        } else {
            Need(active && quote && quote->target_tenths == 279 && quote->header_q16 == 1828455 &&
                     quote->proof_numerator == 279 && quote->proof_denominator == 10,
                 "a parent at or after 20:00 UTC gives 27.9");
        }
    }
    auto off = colour;
    off.hourly_tenths_from = 0;
    Need(!pgn::core::HourlyTenthsActive(off, From + 86400), "0: half merits forever");
    off = colour;
    off.hourly_target_from = 0;
    Need(!pgn::core::HourlyTenthsActive(off, From + 86400), "never without the hourly target");
#endif
    if (failures) return 1;
    std::puts("gold-hourly-target: Alex's rule, 20 control points and the 20:00 UTC boundary: all checks passed");
    return 0;
}
