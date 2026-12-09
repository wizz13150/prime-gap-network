#pragma once
// Number Lens · Disclosure delays: does the time from registration to audit settlement drift or cluster
// over the life of the chain, beyond what chance gives?
//
// Reports registered in the same block are often audited together, so the unit is the registration block:
// for each block, the mean of log(1 + delay) of its settled reports (the log keeps one very late report from
// deciding alone). Ordered by block height:
//   drift      the correlation between block height and that mean (positive: audits get slower);
//   clustering the correlation of each block's mean with the next block's (positive: slow and fast periods).
// Null model "Shuffle": the same block means in a random order over the same heights. Holm for the 2 checks.
// Pure C++, deterministic for a given seed.

#include "science/null_models.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace pgn::science::delays {

inline constexpr std::size_t MaxReports = 50000;
inline constexpr std::size_t MinBlocks = 8;

struct Blocks {
    std::vector<double> heights, means;
};

// (registration height, delay in blocks) per settled report -> one value per registration block.
inline Blocks byBlock(const std::vector<std::pair<std::int64_t, std::int64_t>>& reports)
{
    std::map<std::int64_t, std::pair<double, int>> sums;
    for (const auto& [height, delay] : reports) {
        if (delay < 0) continue;
        auto& s = sums[height];
        s.first += std::log1p(double(delay));
        ++s.second;
    }
    Blocks out;
    for (const auto& [height, s] : sums) {
        out.heights.push_back(double(height));
        out.means.push_back(s.first / s.second);
    }
    return out;
}

inline double pearson(const std::vector<double>& x, const std::vector<double>& y)
{
    const std::size_t n = std::min(x.size(), y.size());
    if (n < 3) return nulls::NaN;
    double mx = 0, my = 0;
    for (std::size_t i = 0; i < n; ++i) mx += x[i], my += y[i];
    mx /= double(n), my /= double(n);
    double sxy = 0, sxx = 0, syy = 0;
    for (std::size_t i = 0; i < n; ++i) {
        sxy += (x[i] - mx) * (y[i] - my);
        sxx += (x[i] - mx) * (x[i] - mx);
        syy += (y[i] - my) * (y[i] - my);
    }
    return sxx > 0 && syy > 0 ? sxy / std::sqrt(sxx * syy) : nulls::NaN;
}

struct DelayTest {
    nulls::Comparison drift, clustering;
    nulls::Look driftLook, clusteringLook;
    int blocks = 0, reports = 0;
};

inline DelayTest test(const std::vector<std::pair<std::int64_t, std::int64_t>>& reports, int worlds = nulls::DefaultWorlds,
                      std::uint64_t seed = nulls::DefaultSeed)
{
    DelayTest out;
    out.reports = int(reports.size());
    if (reports.empty() || reports.size() > MaxReports) return out;
    const auto blocks = byBlock(reports);
    out.blocks = int(blocks.means.size());
    if (blocks.means.size() < MinBlocks) return out;
    const auto first = blocks.means.front();
    if (std::all_of(blocks.means.begin(), blocks.means.end(), [&](double v) { return v == first; })) return out;
    const auto& heights = blocks.heights;
    out.drift = nulls::shuffleTest(blocks.means, [&](const std::vector<double>& m) { return pearson(heights, m); }, worlds, seed);
    out.clustering = nulls::shuffleTest(blocks.means, [](const std::vector<double>& m) { return nulls::lagCorrelation(m, 1); }, worlds, seed + 1);
    auto looks = nulls::correctLooks({{"drift", out.drift.p}, {"clustering", out.clustering.p}});
    out.driftLook = looks[0];
    out.clusteringLook = looks[1];
    if (out.drift.sigmas < 0 && std::isfinite(out.driftLook.adjustedSigmas)) out.driftLook.adjustedSigmas = -out.driftLook.adjustedSigmas;
    if (out.clustering.sigmas < 0 && std::isfinite(out.clusteringLook.adjustedSigmas))
        out.clusteringLook.adjustedSigmas = -out.clusteringLook.adjustedSigmas;
    return out;
}

}  // namespace pgn::science::delays
