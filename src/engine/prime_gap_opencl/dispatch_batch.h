#pragma once

#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace pgn_opencl {

struct DispatchBatch {
    std::uint32_t ceiling;
    double targetMs;
    bool responsive = false;
    std::uint32_t limit = 1;
    bool settled = false;
    std::uint32_t slowUnits = 0;

    std::uint32_t take(std::uint32_t remaining) const { return std::min(limit, remaining); }

    void update(std::uint32_t work, double ms, bool full, double maxGrowth) {
        if (responsive) {
            // One stall is another program using the card; a run of them is a card too slow for its screen.
            slowUnits = work == 1 && ms >= 50.0 ? slowUnits + 1 : 0;
            if (slowUnits == 8)
                throw std::runtime_error("Eight minimum dispatches in a row took 50 ms or more");
            if (ms > targetMs) {
                limit = std::max(1u, std::uint32_t(work * (targetMs / ms)));
            } else if (full && work >= (limit + 1u) / 2u && ms < targetMs - 2) {
                const double growth = std::min(2.0, targetMs / std::max(1.0, ms));
                limit = std::max(limit, std::min(ceiling, std::max(work + 1u, std::uint32_t(work * growth))));
            }
            return;
        }
        const auto previous = limit;
        if (ms > targetMs + 3) {
            limit = std::max(1u, std::uint32_t(work * (targetMs / ms)));
        } else if (work == limit && full && (ms < targetMs - 2 || work == 1)) {
            const double growth = std::min(maxGrowth, targetMs / std::max(1.0, ms));
            limit = std::min(ceiling, std::max(work + 1u, std::uint32_t(work * growth)));
        }
        if (full && work == previous)
            settled = limit == previous;
    }
};

struct WalkSlice {
    std::uint32_t first, groups, candidates;
    bool resume;
};

class WalkDispatch {
    // Wide enough to fill the largest card. The measured time decides how much of it is used.
    static constexpr std::uint32_t maxGroups = 2048, maxCandidates = 512;
    DispatchBatch batch{maxGroups * maxCandidates, 12, true};
    std::uint32_t first = 0, initialized = 0;

public:
    void beginDescriptor() { first = initialized = 0; }
    bool done(std::uint32_t count) const { return first == count; }

    WalkSlice next(std::uint32_t count) const {
        const bool resume = first < initialized;
        const auto groups = batch.take(std::min(maxGroups, (resume ? initialized : count) - first));
        return {first, groups, batch.take(groups * maxCandidates) / groups, resume};
    }

    void completed(WalkSlice slice, double ms, std::uint32_t tests, std::uint32_t lanes, bool pending) {
        const auto work = slice.groups * slice.candidates;
        batch.update(work, ms, tests >= work * lanes / 2, 2.0);
        if (!slice.resume)
            initialized = slice.first + slice.groups;
        // The entire submitted prefix has state. A slower resume can revisit it in smaller slices.
        if (!pending)
            first += slice.groups;
    }
};

} // namespace pgn_opencl
