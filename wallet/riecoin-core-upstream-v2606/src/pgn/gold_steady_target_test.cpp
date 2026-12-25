// Copyright (c) 2026 The PGN developers. MIT.
// Regression cases for the private Robert calibration of the steady target.
#include <pgn/gold_steady_target.h>
#include <cstdio>
#include <deque>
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
    unsigned Merit() const
    {
        const auto quote = Quote(blocks.back(), 55U * 32768U, 64U * 65536U, [](const Block& b) { return std::optional<uint64_t>{b.tickets}; });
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
    std::puts(failures ? "gold-steady-target: FAILED" : "gold-steady-target: ok");
    return failures != 0;
}
