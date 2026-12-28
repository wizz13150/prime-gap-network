#include <cuda_runtime.h>
#include "../src/engine/prime_gap_native/candidate_walk.cuh"
#include "../src/engine/prime_gap_native/candidate_extent.h"
#include "../src/engine/prime_gap_native/pgn_mr96.cuh"
#include "../src/engine/prime_gap_native/window_steps.h"
#include "opencl_cpu_compat.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <numeric>
#include <queue>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using Wide = unsigned __int128;
using Gap = std::pair<Wide, Wide>;

constexpr Wide number(const char *digits) {
    Wide value = 0;
    for (; *digits; ++digits)
        value = value * 10 + unsigned(*digits - '0');
    return value;
}

void require(bool condition, const char *reason) {
    if (!condition)
        throw std::runtime_error(reason);
}

std::vector<uint64_t> sieveWords(Wide origin, uint64_t words) {
    constexpr unsigned depth = 80000;
    std::vector<bool> composite(depth + 1);
    for (unsigned prime = 2; prime * prime <= depth; ++prime)
        if (!composite[prime])
            for (unsigned multiple = prime * prime; multiple <= depth; multiple += prime)
                composite[multiple] = true;

    std::vector<uint64_t> bitmap(words);
    const uint64_t length = words * 240;
    for (unsigned prime = 7; prime <= depth; ++prime) {
        if (composite[prime])
            continue;
        const uint64_t residue = uint64_t(origin % prime);
        for (uint64_t offset = residue ? prime - residue : 0; offset < length; offset += prime) {
            const int index = c30_clsidx[offset % 30];
            if (index >= 0) {
                const uint64_t slot = (offset / 30) * 8 + unsigned(index);
                bitmap[slot >> 6] |= uint64_t(1) << (slot & 63);
            }
        }
    }
    return bitmap;
}

template <int Bits, uint64_t FixedHigh>
bool verifyRawGap(const w_gaprec_t &gap, uint64_t high, scout_arithmetic::PreparedState prepared) {
    if (!gap.gap || gap.slot > UINT64_MAX - gap.gap)
        return false;
    const uint64_t upper = gap.slot + gap.gap;
    if (pgn_mr96::screen13(gap.slot, high) != 1 || pgn_mr96::screen13(upper, high) != 1)
        return false;
    auto state = scout_arithmetic::start_state<Bits>(prepared.muLower, prepared.coefficient);
    for (uint64_t low = gap.slot + 1; low < upper; ++low) {
        if (!(low & 1) || (low % 3 + high % 3) % 3 == 0 || (low % 5 + high % 5) % 5 == 0)
            continue;
        if (w_live_prime<Bits, FixedHigh, false>(low, high, 0, state) && pgn_mr96::screen13(low, high) != 0)
            return false;
    }
    return true;
}

struct WalkResult {
    bool accepted = true;
    unsigned rawCount = 0;
    std::vector<Gap> gaps;
    std::vector<uint64_t> calls;
};

std::vector<Gap> openclRaw(const std::vector<uint64_t> &native, Wide origin, uint64_t scanSlots,
                           unsigned total, uint32_t minimum) {
    using namespace pgn_cpu;
    const uint64_t classOrigin = uint64_t(origin % 210);
    const Wide bitmapOrigin = origin - classOrigin;
    const uint64_t end = pgn_lower_slot(classOrigin + native.size() * 240);
    std::vector<uint32_t> bitmap((end + 31) / 32, UINT32_MAX);
    for (uint64_t slot = pgn_lower_slot(classOrigin); slot < end; ++slot) {
        const uint64_t offset = pgn_walk_value(slot) - classOrigin;
        const uint64_t nativeSlot = offset / 30 * 8 + unsigned(c30_clsidx[offset % 30]);
        if (!(native[nativeSlot / 64] >> (nativeSlot % 64) & 1u))
            bitmap[slot / 32] &= ~(uint32_t(1) << (slot % 32));
    }
    const uint32_t jobs = uint32_t(std::min<uint64_t>(scanSlots, total));
    const PgnWalk walk{classOrigin, scanSlots, end, minimum, jobs};
    const PgnNumber base = pgn_number(uint32_t(bitmapOrigin), uint32_t(bitmapOrigin >> 32),
                                      uint32_t(bitmapOrigin >> 64));
    std::vector<Gap> rows;
    for (uint32_t id = 0; id < jobs; ++id) {
        auto job = pgn_job(walk, id);
        uint64_t slot = pgn_request(bitmap.data(), walk, &job);
        while (slot != pgn_no_position) {
            const uint64_t lower = pgn_test_candidate(base, walk, &job, slot);
            if (lower != pgn_no_position)
                rows.emplace_back(bitmapOrigin + lower, bitmapOrigin + pgn_walk_value(slot));
            slot = pgn_request(bitmap.data(), walk, &job);
        }
    }
    std::sort(rows.begin(), rows.end());
    return rows;
}

template <int Bits = 68, uint64_t FixedHigh = 8, bool ClipAtWordEnd = false>
WalkResult walkPiece(Wide start, Wide owningEnd, Wide scanEnd, uint64_t bitmapWords,
                     unsigned total, uint32_t minimum, bool checkOpencl = false) {
    const Wide origin = start - start % 30;
    const uint64_t originLow = uint64_t(origin);
    const uint64_t high = uint64_t(origin >> 64);
    const auto bitmap = sieveWords(origin, bitmapWords);
    const uint64_t scanSlots = scout_extent::candidate_slots(uint64_t(scanEnd - origin - 1),
                                                            bitmapWords * 64, c30_cls);
    uint32_t steps[8];
    scout_wheel::window_steps(minimum, c30_cls, c30_clsidx, steps);
    const uint64_t span = bitmapWords * 240;
    const uint64_t last = originLow + std::min(span - 1, UINT64_MAX - originLow);
    const auto prepared = scout_arithmetic::prepare_domain(last, uint32_t(high));

    WalkResult result;
    result.calls.resize(total);
    std::array<w_gaprec_t, 4096> rows{};
    for (unsigned lane = 0; lane < total; ++lane) {
        unsigned long long counters[2]{};
        w_owned_slice<Bits, FixedHigh, false, ClipAtWordEnd>(
            bitmap.data(), bitmap.size(), originLow, high, steps, minimum, rows.data(),
            unsigned(rows.size()), counters, c30_cls, 0, total, lane,
            prepared.muLower, prepared.coefficient, scanSlots);
        result.calls[lane] = counters[0];
    }

    result.rawCount = rows[0].gap;
    result.accepted = result.rawCount < rows.size();
    if (checkOpencl && result.accepted) {
        std::vector<Gap> raw;
        for (unsigned row = 1; row <= result.rawCount; ++row) {
            const Wide lower = Wide(high) << 64 | rows[row].slot;
            raw.emplace_back(lower, lower + rows[row].gap);
        }
        std::sort(raw.begin(), raw.end());
        require(raw == openclRaw(bitmap, origin, scanSlots, total, minimum),
                "Native CUDA and OpenCL returned different raw rows");
    }
    for (unsigned row = 1; result.accepted && row <= result.rawCount; ++row)
        result.accepted = verifyRawGap<Bits, FixedHigh>(rows[row], high, prepared);
    if (!result.accepted)
        return result;

    for (unsigned row = 1; row <= result.rawCount; ++row) {
        const Wide lower = Wide(high) << 64 | rows[row].slot;
        const Wide upper = lower + rows[row].gap;
        if (lower >= start && lower < owningEnd && upper < scanEnd)
            result.gaps.emplace_back(lower, upper);
    }
    std::sort(result.gaps.begin(), result.gaps.end());
    return result;
}

void printFill(const std::vector<uint64_t> &calls, unsigned width) {
    uint64_t staticSlots = 0;
    for (std::size_t start = 0; start < calls.size(); start += width) {
        const auto first = calls.begin() + start;
        const auto end = calls.begin() + std::min(start + width, calls.size());
        staticSlots += width * *std::max_element(first, end);
    }
    // Refill a lane with the next logical slice in the same work-group pool.
    const unsigned groupJobs = width * pgn_cpu::PGN_JOBS_PER_LANE;
    uint64_t refillSlots = 0;
    for (std::size_t start = 0; start < calls.size(); start += groupJobs) {
        std::priority_queue<uint64_t, std::vector<uint64_t>, std::greater<uint64_t>> available;
        for (unsigned lane = 0; lane < width; ++lane)
            available.push(0);
        uint64_t rounds = 0;
        for (std::size_t next = start; next < std::min(start + groupJobs, calls.size()); ++next) {
            const uint64_t finish = available.top() + calls[next];
            available.pop();
            available.push(finish);
            rounds = std::max(rounds, finish);
        }
        refillSlots += width * rounds;
    }
    const uint64_t tests = std::accumulate(calls.begin(), calls.end(), uint64_t(0));
    std::printf("width=%u tests=%llu static=%.3f%% grouped_refill_model=%.3f%%\n", width,
                static_cast<unsigned long long>(tests), 100.0 * double(tests) / double(staticSlots),
                100.0 * double(tests) / double(refillSlots));
}
} // namespace

int main() try {
    std::fill_n(c30_clsidx, 30, int8_t(-1));
    for (unsigned c = 0; c < 8; ++c)
        c30_clsidx[c30_cls[c]] = int8_t(c);

    constexpr Wide splitLeft = number("160696461657079905863");
    constexpr Wide divider = number("160696461657079906273");
    constexpr Wide splitRight = splitLeft + 956;
    auto state = scout_arithmetic::start_state<68>(0, 0);
    require(w_live_prime<68, 8, false>(uint64_t(divider), 8, 0, state), "CUDA rejected the split anchor");
    require(pgn_mr96::screen13(uint64_t(divider), 8) == 0, "CUDA endpoint check accepted the split anchor");
    require(verifyRawGap<68, 8>({uint64_t(splitLeft), 956, 0}, 8, {}),
            "CUDA rejected the actual gap when tested directly");
    for (const unsigned lanes : {1u, 32u, 64u, 1024u}) {
        for (const uint32_t floor : {900u, 954u}) {
            const auto omitted = walkPiece(splitLeft, splitRight + 1, splitRight + 1, 5, lanes, floor, true);
            require(omitted.accepted && omitted.rawCount == 0, "CUDA reported the split 956 gap");
        }
        const auto rejected = walkPiece(splitLeft, splitRight + 1, splitRight + 1, 5, lanes, 546, true);
        require(!rejected.accepted && rejected.rawCount != 0 && rejected.gaps.empty(),
                "CUDA did not reject a reported gap incident to the split anchor");
    }

    constexpr Wide longLeft = number("150034613206400187773");
    constexpr Wide longRight = longLeft + 1220;
    const std::vector<Gap> expected{{longLeft, longRight}};
    const auto full = walkPiece(longLeft, longRight + 1, longRight + 1, 7, 64, 1220);
    require(full.accepted && full.gaps == expected, "CUDA lost the exact-threshold gap across slices");
    const auto first = walkPiece(longLeft, longLeft + 600, longRight + 1, 7, 64, 1220);
    const auto second = walkPiece(longLeft + 600, longRight + 1, longRight + 1, 4, 64, 1220);
    require(first.accepted && first.gaps == expected && second.accepted && second.gaps.empty(),
            "CUDA assigned the halo gap to the wrong descriptor");
    const auto outside = walkPiece(longLeft, longRight, longRight, 7, 64, 1220);
    const auto clipped = walkPiece<68, 8, true>(longLeft, longRight, longRight, 7, 64, 1220);
    require(outside.accepted && clipped.accepted && outside.gaps.empty() && clipped.gaps.empty(),
            "CUDA credited a gap beyond the requested end");
    require(outside.rawCount == 1 && clipped.rawCount == 0,
            "CUDA clip specialization did not change raw rows as expected");
    std::puts("CUDA/OpenCL raw rows match at 900/954/546; CUDA refusal, exact threshold and ownership passed");

    constexpr Wide start = number("150034613206400186773");
    const auto occupancy = walkPiece(start, start + 16'000'000, start + 16'000'000, 66'667, 1024, 960);
    require(occupancy.accepted, "CUDA rejected the occupancy fixture");
    printFill(occupancy.calls, 32);
    printFill(occupancy.calls, 64);
    return 0;
} catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
