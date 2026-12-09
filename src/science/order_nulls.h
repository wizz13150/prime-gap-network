#pragma once
// Number Lens · Numerical and chain order: is the chain's order related to the number line, beyond chance?
//
// Observed: Spearman's rank correlation between each revealed report's place on the number line and its
// block (registration or audit settlement), exactly as the page draws it: ties in block height keep
// number-line order, rho = 1 - 6 sum(d^2) / (n (n^2 - 1)).
// Null model "Shuffle": the same blocks dealt to the reports in a random order. It keeps how many reports
// each block holds and asks only whether their order along the number line matters.
// Pure C++, deterministic for a given seed.

#include "science/null_models.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <string>
#include <vector>

namespace pgn::science::orders {

inline constexpr int MinReports = 3;  // fewer reports: no correlation is drawn

// Exact decimals without leading zeros: shorter is smaller, then digit by digit.
inline bool decimalLess(const std::string& a, const std::string& b)
{
    return a.size() != b.size() ? a.size() < b.size() : a < b;
}

// blocks[i] is the block of the i-th report in number-line order.
inline double spearman(const std::vector<double>& blocks)
{
    const std::size_t n = blocks.size();
    if (n < std::size_t(MinReports)) return extremes::NaN;
    std::vector<std::size_t> chain(n);
    std::iota(chain.begin(), chain.end(), std::size_t(0));
    std::sort(chain.begin(), chain.end(), [&](std::size_t a, std::size_t b) {
        return blocks[a] != blocks[b] ? blocks[a] < blocks[b] : a < b;
    });
    double d2 = 0;
    for (std::size_t r = 0; r < n; ++r) {
        const double d = double(chain[r]) - double(r);
        d2 += d * d;
    }
    const double N = double(n);
    return 1 - 6 * d2 / (N * (N * N - 1));
}

inline nulls::Comparison test(const std::vector<double>& blocks, int worlds = nulls::DefaultWorlds,
                              std::uint64_t seed = nulls::DefaultSeed)
{
    if (blocks.size() < std::size_t(MinReports)) return nulls::compare(extremes::NaN, {});
    return nulls::shuffleTest(blocks, [](const std::vector<double>& b) { return spearman(b); }, worlds, seed);
}

}  // namespace pgn::science::orders
