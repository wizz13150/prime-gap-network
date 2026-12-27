// Copyright (c) 2026 The PGN developers. MIT.
// Regression cases for the private Robert calibration of the steady target.
#include <pgn/gold_steady_target.h>
#include <cstdio>
#include <deque>
#include <limits>
namespace {
using namespace pgn::core::steady_gold;
int failures{};
struct Block {
    int nHeight;
    const Block* pprev;
    int64_t time;
    uint32_t nBits;
    uint64_t tickets;
    int64_t GetBlockTime() const { return time; }
};
constexpr uint32_t Q16(unsigned hundredths) { return uint32_t((uint64_t(hundredths) * 65536 + 99) / 100); }
struct Branch {
    std::deque<Block> blocks{{0, nullptr, 1797000000, Q16(2750), 0}};
    Branch& Add(int count, int64_t gap, uint64_t tickets, unsigned merit)
    {
        for (; count > 0; --count) blocks.push_back({blocks.back().nHeight + 1, &blocks.back(), blocks.back().time + gap, Q16(merit), tickets});
        return *this;
    }
    Branch() = default;
    Branch(const Branch&) = delete;
    unsigned Merit(bool settled = false, int64_t waited = 0) const
    {
        const auto tickets = [](const Block& b) { return std::optional<uint64_t>{b.tickets}; };
        const auto quote = settled ? SettledQuote(blocks.back(), 55U * 32768U, 64U * 65536U, tickets, waited)
                                   : Quote(blocks.back(), 55U * 32768U, 64U * 65536U, tickets);
        if (!quote || quote->target_tenths != uint64_t(quote->header_q16) * 100 / 65536 / 10 ||
            uint64_t(quote->header_q16) * quote->proof_denominator != uint64_t(quote->proof_numerator) * 65536) return 0;
        return unsigned(uint64_t(quote->header_q16) * 100 / 65536);
    }
};
void Need(unsigned found, unsigned low, unsigned high, const char* what)
{
    if (found >= low && found <= high) return;
    std::fprintf(stderr, "FAIL: %s: %u, not %u to %u\n", what, found, low, high);
    ++failures;
}
void Need(unsigned found, unsigned wanted, const char* what) { Need(found, wanted, wanted, what); }
} // namespace
int main()
{
    // 25 + ln(T x 15400 / 2557) / ln 3.05 for T audited tickets every ten minutes, to the nearest hundredth.
    Need(Branch{}.Add(200, 600, 6, 2812).Merit(), 2822, "6 tickets every ten minutes");
    Need(Branch{}.Add(200, 600, 12, 2875).Merit(), 2884, "12");
    Need(Branch{}.Add(200, 600, 24, 2938).Merit(), 2946, "24");
    Need(Branch{}.Add(200, 600, 120, 3085).Merit(), 3090, "120");
    Need(Branch{}.Add(200, 600, 1, 2750).Merit(), 2750, "the floor");
    Need(Branch{}.Merit(), 2750, "a chain without a block");
    Need(Branch{}.Add(1, 600, 6, 2750).Merit(), 2822, "the first block");
    Need(Branch{}.Add(1, 1, 6, 2750).Merit(), 2822, "a first block after a second counts over ten minutes");
    Need(Branch{}.Add(200, 600, 0, 3085).Merit(), 2750, "no ticket for an hour");
    // The rate counts, not how the blocks cut it.
    Need(Branch{}.Add(200, 300, 3, 2812).Merit(), 2822, "blocks twice as often");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(1, 3600, 36, 2812).Merit(), 2822, "an hour without a block, then its tickets");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(1, 1800, 18, 2812).Merit(), 2822, "half an hour");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(1, 86400, 864, 2812).Merit(), 2822, "a day");
    // Power doubles: a sixth of the way after ten minutes, all of it after an hour, never beyond.
    Need(Branch{}.Add(200, 600, 6, 2812).Add(1, 600, 12, 2822).Merit(), 2836, "twice the power, ten minutes");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(3, 600, 12, 2822).Merit(), 2858, "half an hour");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(6, 600, 12, 2822).Merit(), 2884, "an hour");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(36, 600, 3000, 3377).Add(6, 600, 6, 3377).Merit(), 2822, "500 times the network left an hour ago");
    // Dates that go back by a few seconds, and many blocks in a few seconds: an answer, always.
    Need(Branch{}.Add(200, 600, 6, 2812).Add(3, -5, 2, 2812).Merit(), 2822, 2836, "dates that go back");
    Need(Branch{}.Add(3000, 1, 1, 2812).Merit(), 3235, "3000 blocks in 3000 seconds");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(3, 0, 2, 2812).Merit(), 2822, 2836, "equal times");
    Need(Branch{}.Add(50, 600, 1000000000, 6400).Merit(), 4519, "a billion tickets");
    const Step crowd{0, 600, 1000000};
    Need(Hundredths({&crowd, 1}, 2750, 3000), 3000, "never above the maximum");
    // A block whose tickets are not known yet: no answer, the block is held.
    Branch branch; // Blocks point to each other: never copied.
    branch.Add(20, 600, 6, 2812);
    if (Quote(branch.blocks.back(), 55U * 32768U, 64U * 65536U, [](const Block& b) { return b.nHeight == 18 ? std::optional<uint64_t>{} : std::optional<uint64_t>{b.tickets}; })) Need(1, 0, "a missing answer");
    // Each ticket over the time it was computed in: the same rate as long as nothing waits.
    Need(Branch{}.Add(200, 600, 6, 2812).Merit(true), 2822, "settled, 6 tickets every ten minutes");
    // A genesis dated ten days before the first block: the empty days are nobody's time.
    for (const int blocks : {1, 3, 12, 200}) {
        Need(Branch{}.Add(1, 864000, 0, 2750).Add(blocks, 600, 6, 2822).Merit(true), 2822, "settled, a chain opened ten days after its genesis");
    }
    Need(Branch{}.Add(1, 864000, 0, 2750).Add(1, 14400, 0, 2750).Add(1, 600, 144, 2750).Merit(true), 2822, "settled, four hours without a block after the first still count");
    Need(Branch{}.Add(200, 600, 120, 3085).Merit(true), 3090, "settled, 120");
    Need(Branch{}.Add(200, 300, 3, 2812).Merit(true), 2822, "settled, blocks twice as often");
    Need(Branch{}.Merit(true), 2750, "settled, a chain without a block");
    Need(Branch{}.Add(1, 600, 6, 2750).Merit(true), 2822, "settled, the first block");
    Need(Branch{}.Add(200, 600, 0, 3085).Merit(true), 2750, "settled, no ticket for an hour");
    // Forty minutes without a block. The next one takes the tickets of the ten minutes before; the audits of the others
    // start on it, and they come with the block after it.
    Need(Branch{}.Add(200, 600, 6, 2812).Add(1, 2400, 6, 2812).Merit(), 2750, 2790, "a long wait, as today: a fall");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(1, 2400, 6, 2812).Merit(true), 2822, "settled, a long wait");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(1, 2400, 6, 2812).Add(1, 5, 0, 2812).Merit(true), 2822, "settled, a block five seconds later");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(1, 2400, 6, 2812).Add(1, 600, 24, 2812).Merit(true), 2822, "settled, then its tickets");
    // Power doubles: all of it is seen two hours later, and two hours after it is gone.
    Need(Branch{}.Add(200, 600, 6, 2812).Add(13, 600, 12, 2822).Merit(true), 2884, "settled, twice the power");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(36, 600, 3000, 3377).Add(13, 600, 6, 3377).Merit(true), 3100, 3400, "settled, 500 times the network left two hours ago: read over four");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(36, 600, 3000, 3377).Add(25, 600, 6, 3377).Merit(true), 2822, "settled, four hours ago");
    Need(Branch{}.Add(200, 600, 12, 2884).Add(13, 600, 6, 2822).Merit(true), 2822, "settled, half of the network left two hours ago");
    Need(Branch{}.Add(200, 600, 17, 2916).Add(13, 600, 6, 2822).Merit(true), 2822, "settled, nearly two thirds");
    // Six blocks dated as early as their miners could, then an honest one: an hour is skipped at the start of the window.
    Need(Branch{}.Add(200, 600, 6, 2812).Add(6, 1, 6, 2812).Add(1, 4194, 6, 2812).Add(7, 600, 6, 2812).Merit(true), 2822, 2835, "settled, an hour skipped by false dates");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(3, -5, 0, 2812).Merit(true), 2822, "settled, dates that go back");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(3, 0, 0, 2812).Merit(true), 2822, "settled, equal times");
    Need(Branch{}.Add(3000, 1, 1, 2812).Merit(true), 3240, "settled, 3000 blocks in 3000 seconds: 3000 tickets in the 2820 before the last mark");
    // A ticket that starts after a long wait: 25 + ln(T x 15400 / 2557) / ln 3.05, the wait added to the two hours of T.
    Branch six, crowd_left;
    six.Add(200, 600, 6, 2812);
    crowd_left.Add(200, 600, 120, 3085);
    Need(six.Merit(true, 300), 2818, "five minutes waited");
    Need(six.Merit(true, 3600), 2785, "an hour");
    Need(six.Merit(true, 7200), 2760, "two hours");
    Need(six.Merit(true, 10800), 2750, "three hours: the floor");
    Need(crowd_left.Merit(true, 3600), 3054, "120 tickets, an hour");
    Need(crowd_left.Merit(true, 72000), 2875, "twenty hours");
    Need(crowd_left.Merit(true, 7 * 86400), 2750, "a week");
    Need(crowd_left.Merit(true, std::numeric_limits<int64_t>::max()), 2750, "beyond every clock");
    for (int64_t waited = 300; waited <= 7 * 86400; waited += 300)
        if (crowd_left.Merit(true, waited) > crowd_left.Merit(true, waited - 300)) Need(1, 0, "a wait never raises the target");
    // The chain itself, 24 Dec 2026: blocks 988 to 1002, seconds since the block before and audited tickets.
    Branch real;
    real.Add(60, 600, 7, 2838);
    unsigned lowest{9999}, highest{}, fallen{9999};
    constexpr struct { int seconds; unsigned tickets; } Seen[]{{195, 3}, {174, 2}, {346, 4}, {51, 0}, {1309, 5}, {8, 0}, {261, 15}, {866, 2}, {31, 6}, {348, 6}, {2616, 5}, {677, 30}, {15, 1}, {3302, 7}, {9, 0}};
    for (const auto& [seconds, tickets] : Seen) {
        real.Add(1, seconds, tickets, 2838);
        lowest = std::min(lowest, real.Merit(true)), highest = std::max(highest, real.Merit(true)), fallen = std::min(fallen, real.Merit());
    }
    std::printf("blocks 988 to 1002: %u to %u settled, %u at the lowest today\n", lowest, highest, fallen);
    Need(fallen, 2750, 2780, "the falls of 24 Dec 2026");
    Need(lowest, 2810, 2850, "settled, no fall");
    Need(highest, 2820, 2860, "settled, no jump");
    std::puts(failures ? "gold-steady-target: FAILED" : "gold-steady-target: ok");
    return failures != 0;
}
