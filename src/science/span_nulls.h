#pragma once
// Number Lens · Disclosure span: are the breaks between revealed reports longer (or more numerous) than if
// the same amount of revealed work had been placed at random over the same span?
//
// The page measures, in ticket widths: the span C, the covered ticket positions K, its largest break and its
// number of breaks. The real span starts at the first report and ends with the last one, so every random
// world keeps the first and the last position covered and places the other K - 2 at random in between.
// Reports of other widths are counted in ticket widths: the model places ticket widths, not reports.
// Pure C++, deterministic for a given seed.

#include "science/null_models.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <vector>

namespace pgn::science::spans {

inline constexpr std::int64_t MaxCells = std::int64_t(1) << 40;
inline constexpr std::int64_t MaxCovered = 200000;  // with 99 worlds at least: about 2e7 placements, a few seconds
inline constexpr double WorkBudget = 2.0e7;  // covered positions x worlds: bounds the time of one answer

struct Breaks {
    std::int64_t largest = 0;
    std::int64_t count = 0;
};

// Breaks between sorted covered positions (positions not covered, between two covered ones).
inline Breaks breaks(const std::vector<std::int64_t>& sorted)
{
    Breaks b;
    for (std::size_t i = 1; i < sorted.size(); ++i) {
        const std::int64_t gap = sorted[i] - sorted[i - 1] - 1;
        if (gap > 0) {
            ++b.count;
            b.largest = std::max(b.largest, gap);
        }
    }
    return b;
}

struct SpanTest {
    nulls::Comparison largest, count;
    int worlds = 0;
};

inline int worldsFor(std::int64_t covered, int wanted = nulls::DefaultWorlds)
{
    const double budget = WorkBudget / double(std::max<std::int64_t>(covered, 1));
    return int(std::clamp(budget, double(nulls::MinWorlds + 80), double(wanted)));
}

inline SpanTest test(std::int64_t cells, std::int64_t covered, std::int64_t largest, std::int64_t count,
                     int worlds = -1, std::uint64_t seed = nulls::DefaultSeed)
{
    SpanTest out;
    if (cells < 3 || cells > MaxCells || covered < 2 || covered > cells || covered > MaxCovered || largest < 0 || count < 0)
        return out;
    out.worlds = worlds > 0 ? worlds : worldsFor(covered);
    nulls::Rng rng(seed);
    std::vector<double> largestWorlds, countWorlds;
    std::vector<std::int64_t> picked;
    std::unordered_set<std::int64_t> seen;
    const std::int64_t inner = cells - 2, wantedInner = covered - 2;
    for (int w = 0; w < out.worlds; ++w) {
        picked.assign({0, cells - 1});
        if (wantedInner > 0) {
            // Floyd's sampling: wantedInner distinct positions among 1 .. cells - 2.
            seen.clear();
            for (std::int64_t j = inner - wantedInner; j < inner; ++j) {
                const auto t = std::int64_t(rng.below(std::size_t(j + 1)));
                seen.insert(seen.count(t) ? j : t);
            }
            for (auto p : seen) picked.push_back(p + 1);
        }
        std::sort(picked.begin(), picked.end());
        const auto b = breaks(picked);
        largestWorlds.push_back(double(b.largest));
        countWorlds.push_back(double(b.count));
    }
    out.largest = nulls::compare(double(largest), largestWorlds);
    out.count = nulls::compare(double(count), countWorlds);
    return out;
}

}  // namespace pgn::science::spans
