#include "engine/prime_gap_opencl/dispatch_batch.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>

using pgn_opencl::DispatchBatch;
using pgn_opencl::RadeonWalkDispatch;

void expect(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

int main() {
    DispatchBatch sieve{128, 12, true};
    for (const auto work : {1u, 2u, 4u, 8u, 16u, 24u}) {
        expect(sieve.take(128) == work, "Incorrect sieve adjustment during warmup");
        sieve.update(work, work * 0.5, true, 8.0);
    }
    sieve.update(24, 60.0, true, 8.0);
    expect(sieve.take(128) == 4, "First dispatch after a fivefold slowdown must shrink");
    sieve.update(4, 10.0, true, 8.0);
    expect(sieve.take(128) == 4, "The reduced sieve dispatch must remain stable");

    bool refused = false, reached = false;
    try {
        DispatchBatch minimum{128, 12, true};
        for (int stall = 0; stall < 7; ++stall) minimum.update(1, 50.0, true, 8.0);
        minimum.update(1, 9.0, false, 8.0);
        for (int stall = 0; stall < 7; ++stall) minimum.update(1, 50.0, true, 8.0);
        expect(minimum.take(128) == 1, "A stall must leave the smallest dispatch");
        reached = true;
        minimum.update(1, 50.0, true, 8.0);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    expect(reached && refused, "Only a run of minimum-size overruns stops the card");

    constexpr auto count = 72u, lanes = 64u;
    RadeonWalkDispatch walk;
    for (unsigned i = 0; i < 6; ++i) {
        const auto pack = walk.next(count);
        const auto work = pack.groups * pack.candidates;
        walk.completed(pack, work * 0.5, work * lanes, lanes, false);
    }
    walk.beginDescriptor();
    std::array<unsigned, count> remaining{};
    std::array<bool, count> initialized{};
    unsigned expected = 0, performed = 0, sends = 0;
    for (unsigned i = 0; i < count; ++i) {
        remaining[i] = 2 + i % 5;
        expected += remaining[i];
    }
    while (!walk.done(count)) {
        const auto pack = walk.next(count);
        const auto ms = pack.groups * pack.candidates * 1.5;
        expect(ms < 50.0, "The threefold slowdown should fit inside the headroom");
        expect(sends < 200, "The resumed work failed to make progress");
        if (sends == 0)
            expect(!pack.resume && pack.groups == 24 && ms == 36.0, "The next descriptor must inherit the timing");
        if (sends == 1)
            expect(pack.resume && pack.first == 0 && pack.groups == 8 && ms == 12.0,
                   "A slow partial dispatch must shrink the very next resume");
        unsigned tests = 0;
        bool pending = false;
        for (auto group = pack.first; group < pack.first + pack.groups; ++group) {
            expect(initialized[group] == pack.resume, "A resumed group was lost or initialized twice");
            initialized[group] = true;
            const auto checked = std::min(remaining[group], pack.candidates);
            remaining[group] -= checked;
            tests += checked;
            pending = pending || remaining[group] != 0;
        }
        performed += tests;
        walk.completed(pack, ms, tests * lanes, lanes, pending);
        ++sends;
    }
    expect(performed == expected, "Repartitioning did not conserve the modeled candidates");
    std::cout << "Radeon sieve at 5x: 24 groups/60 ms -> 4 groups/10 ms; minimum overrun refused\n"
              << "Radeon walk at 3x: 24 groups/36 ms -> 8 groups/12 ms; "
              << performed << " modeled candidates across " << sends << " dispatches\n";
}
