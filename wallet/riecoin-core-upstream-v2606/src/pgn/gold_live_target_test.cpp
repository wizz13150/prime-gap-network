// Copyright (c) 2026 The PGN developers. MIT.
// The live Gold target: fixed histories, and the same 4,000 random ones as tests/test_gold_live_target.py.
#include <pgn/gold_live_target.h>
#include <cstdio>
#include <deque>
namespace {
using namespace pgn::core::live_gold;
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
constexpr uint32_t Minimum{55U * 32768U}, Maximum{64U * 65536U};
struct Branch {
    std::deque<Block> blocks{{0, nullptr, 1797000000, Q16(2750), 0}};
    Branch& Add(int count, int64_t gap, uint64_t tickets, unsigned merit)
    {
        for (; count > 0; --count) blocks.push_back({blocks.back().nHeight + 1, &blocks.back(), blocks.back().time + gap, Q16(merit), tickets});
        return *this;
    }
    Branch() = default;
    Branch(const Branch&) = delete;
    uint32_t Target(int64_t waited = 0, bool newest = true) const
    {
        const auto quote = Quote(blocks.back(), blocks.back().time + waited, newest, Minimum, Maximum,
                                 [](const Block& b) { return std::optional<uint64_t>{b.tickets}; });
        if (!quote || quote->target_tenths * 10U != uint64_t(quote->header_q16) * 100 / 65536 ||
            uint64_t(quote->proof_numerator) * 65536 != uint64_t(quote->header_q16) * quote->proof_denominator) { ++failures; return 0; }
        return quote->header_q16;
    }
    unsigned Merit(int64_t waited = 0, bool newest = true) const { return unsigned(uint64_t(Target(waited, newest)) * 10 / 65536); }
};
void Need(unsigned found, unsigned expected, const char* what)
{
    if (found != expected) { ++failures; std::printf("%s: %u, expected %u\n", what, found, expected); }
}
uint64_t Random()
{
    static uint64_t state{20261223};
    state = state * 6364136223846793005U + 1442695040888963407U;
    return state >> 33;
}
} // namespace
int main()
{
    Need(Branch{}.Merit(), 275, "genesis");
    Need(Branch{}.Add(1, 600, 5, 2750).Merit(), 281, "first block");
    Need(Branch{}.Add(200, 600, 6, 2820).Merit(), 282, "six tickets every ten minutes");
    Need(Branch{}.Add(200, 600, 60, 3030).Merit(), 303, "ten times more");
    // A ten times stronger miner arrives: the last ten minutes count for half.
    Need(Branch{}.Add(200, 600, 6, 2820).Add(1, 600, 60, 2820).Merit(), 298, "ten minutes after a big miner came");
    Need(Branch{}.Add(200, 600, 6, 2820).Add(3, 600, 60, 2820).Merit(), 302, "thirty minutes after");
    // Hidden tickets: half of the work the Golds prove.
    Need(Branch{}.Add(200, 600, 0, 3030).Merit(), 297, "hidden tickets");
    // The net: one merit per ten minutes after thirty, only while no block came after, never under the minimum.
    Need(Branch{}.Add(200, 600, 600, 3240).Merit(1800), 323, "thirty minutes");
    Need(Branch{}.Add(200, 600, 600, 3240).Merit(1859), 323, "under one tenth");
    Need(Branch{}.Add(200, 600, 600, 3240).Merit(1860), 322, "one tenth");
    Need(Branch{}.Add(200, 600, 600, 3240).Merit(3600), 293, "one hour");
    Need(Branch{}.Add(200, 600, 600, 3240).Merit(86400), 275, "the minimum");
    Need(Branch{}.Add(200, 600, 600, 3240).Merit(86400, false), 323, "a block came after");
    Need(Branch{}.Add(200, 600, 600, 3240).Merit(-7200), 323, "a ticket dated before the block");
    // Two blocks of the same ten minutes give the same target, whatever the second one settles.
    Need(Branch{}.Add(200, 600, 6, 2820).Add(1, 100, 6, 2820).Merit() , Branch{}.Add(200, 600, 6, 2820).Add(1, 100, 6, 2820).Add(1, 100, 9000, 3500).Merit(), "same ten minutes");
    {
        Branch held;
        held.Add(20, 600, 6, 2820);
        if (Quote(held.blocks.back(), held.blocks.back().time, true, Minimum, Maximum, [](const Block& b) {
                return b.nHeight == 19 ? std::optional<uint64_t>{} : std::optional<uint64_t>{b.tickets}; })) { ++failures; std::puts("unknown tickets were judged"); }
    }
    uint64_t digest{14695981039346656037U};
    for (int i = 0; i < 4000; ++i) {
        Branch branch;
        branch.blocks.back().time += int64_t(Random() % 600);
        const auto count = 1 + Random() % 80, spread = 1 + Random() % 2400, size = Random() % 14;
        for (uint64_t k = 0; k < count; ++k) {
            const auto gap = int64_t(Random() % spread) - 15;
            const auto tickets = Random() % (uint64_t{1} << size);
            branch.Add(1, gap, tickets, unsigned(2750 + Random() % 1500));
        }
        const auto waited = int64_t(Random() % 12000) - 1000;
        const auto target = branch.Target(waited, Random() % 2 == 0);
        for (int b = 0; b < 4; ++b) digest = (digest ^ (target >> (8 * b) & 255)) * 1099511628211U;
    }
    if (digest != 6547508481537466033U) { ++failures; std::printf("digest %llu\n", static_cast<unsigned long long>(digest)); }
    std::puts(failures ? "gold-live-target: FAILED" : "gold-live-target: ok");
    return failures != 0;
}
