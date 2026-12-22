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
        if (!quote || quote->target_tenths * 10U != uint64_t(quote->header_q16) * 100 / 65536 ||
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
    // 25 + log_3.05((15400 / 2557) * 2.4 * H); n tickets of 250 T every ten minutes are H = n / 2.4 T/s.
    Need(Branch{}.Add(200, 600, 6, 2812).Merit(), 2820, "2.5 T/s");
    Need(Branch{}.Add(200, 600, 12, 2875).Merit(), 2880, "5 T/s");
    Need(Branch{}.Add(200, 600, 24, 2938).Merit(), 2950, "10 T/s");
    Need(Branch{}.Add(200, 600, 120, 3085).Merit(), 3090, "50 T/s");
    Need(Branch{}.Add(200, 600, 1, 2750).Merit(), 2750, "the floor");
    Need(Branch{}.Merit(), 2750, "a chain without a block");
    Need(Branch{}.Add(1, 600, 6, 2750).Merit(), 2750, "the first block");
    // The two clamps on fixed histories.
    Need(Branch{}.Add(200, 600, 300, 2812).Merit(), 2870, "50 false tickets for each real one");
    Need(Branch{}.Add(200, 600, 0, 3085).Merit(), 3020, "hidden tickets");
    // Chance: one hour without a block, then the tickets of that hour. The target hardly moves.
    Need(Branch{}.Add(200, 600, 6, 2812).Add(1, 3600, 36, 2812).Merit(), 2810, "one hour of bad luck");
    // A miner of 500 times the network leaves: its last target needs one block, and that block brings the target down.
    Need(Branch{}.Add(200, 600, 6, 2812).Add(36, 600, 3000, 3377).Merit(), 3360, "500 times the network");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(36, 600, 3000, 3377).Add(1, 86400, 864, 3377).Merit(), 2870, "after it leaves");
    // Dates that go back by a few seconds, and many blocks in a few seconds: an answer, always.
    Need(Branch{}.Add(200, 600, 6, 2812).Add(3, -5, 2, 2812).Merit(), 2820, "dates that go back");
    Need(Branch{}.Add(3000, 1, 1, 2812).Merit(), 3230, "3000 blocks in 3000 seconds");
    Need(Branch{}.Add(200, 600, 6, 2812).Add(3, 0, 2, 2812).Merit(), 2830, "equal times");
    Need(Branch{}.Add(200, 600, 120, 3085).Add(1, 21599, 2500, 3085).Merit(), 2890, "just under 6h");
    Need(Branch{}.Add(200, 600, 120, 3085).Add(1, 21600, 2500, 3085).Merit(), 2830, "6h");
    Need(Branch{}.Add(200, 600, 120, 3085).Add(1, 21601, 2500, 3085).Merit(), 2830, "just over 6h");
    Need(Branch{}.Add(200, 600, 120, 3085).Add(1, 43200, 2500, 3085).Merit(), 2760, "12h");
    Need(Branch{}.Add(200, 600, 120, 3085).Add(1, 86400, 864, 3085).Merit(), 2750, "24h");
    Need(Branch{}.Add(4000, 10, 4, 3000).Add(2000, 10, 1, 3000).Merit(), 3300, "read cap");
    // A block whose tickets are not known yet: no answer, the block is held.
    Branch branch; // Blocks point to each other: never copied.
    branch.Add(20, 600, 6, 2812);
    if (Quote(branch.blocks.back(), 55U * 32768U, 64U * 65536U, [](const Block& b) { return b.nHeight == 9 ? std::optional<uint64_t>{} : std::optional<uint64_t>{b.tickets}; })) Need(1, 0, "a missing answer");
    std::puts(failures ? "gold-steady-target: FAILED" : "gold-steady-target: ok");
    return failures != 0;
}
