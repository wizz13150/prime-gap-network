#pragma once
// Number Lens: one shared way to compare a measured value with chance (Alex, 9 Dec 2026: add null models).
//
// A null model is a recipe that makes "random worlds" measured exactly like the real data. Each view:
//   1. measures its statistic on the real data;
//   2. measures the same statistic on many worlds drawn from the null model (seeded, reproducible);
//   3. reports where the real value falls: the 95 % band of the worlds, an empirical p-value, and the
//      equivalent number of sigmas, read on one common scale (ordinary, worth a look, rare, check twice).
// Shuffle keeps the same values in a random order (it tests order, not values). Cramer and Granville
// live in gap_extremes.h and plug in here through their simulated values.
//
// "Sigma" here always means this equivalent of a two-sided normal tail. No sigma is given without enough
// worlds to support it: with N worlds the smallest p-value that can be claimed is 1/(N+1).
// Pure C++, deterministic for a given seed.

#include "science/gap_extremes.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace pgn::science::nulls {

using extremes::NaN;
using extremes::Rng;

inline constexpr int MinWorlds = 19;       // fewer worlds: no band and no sigma (1/20 is the coarsest p)
inline constexpr int DefaultWorlds = 999;  // p resolution 0.001, about 3.3 sigma
inline constexpr std::uint64_t DefaultSeed = 20261209;

// Fisher-Yates with the shared SplitMix64 generator: the same permutation on every platform.
template <typename T>
void shuffle(std::vector<T>& values, Rng& rng)
{
    for (std::size_t i = values.size(); i > 1; --i) std::swap(values[i - 1], values[rng.below(i)]);
}

// Normal tail and its inverse (Acklam's rational approximation, refined by one Halley step).
inline double upperTail(double z) { return 0.5 * std::erfc(z / std::sqrt(2.0)); }
inline double quantile(double p)
{
    if (!(p > 0 && p < 1)) return NaN;
    static const double a[] = {-3.969683028665376e+01, 2.209460984245205e+02, -2.759285104469687e+02,
                               1.383577518672690e+02, -3.066479806614716e+01, 2.506628277459239e+00};
    static const double b[] = {-5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02,
                               6.680131188771972e+01, -1.328068155288572e+01};
    static const double c[] = {-7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00,
                               -2.549732539343734e+00, 4.374664141464968e+00, 2.938163982698783e+00};
    static const double d[] = {7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00,
                               3.754408661907416e+00};
    const double low = 0.02425;
    double x;
    if (p < low) {
        const double q = std::sqrt(-2 * std::log(p));
        x = (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
            ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1);
    } else if (p <= 1 - low) {
        const double q = p - 0.5, r = q * q;
        x = (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q /
            (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1);
    } else {
        const double q = std::sqrt(-2 * std::log(1 - p));
        x = -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
            ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1);
    }
    const double e = 0.5 * std::erfc(-x / std::sqrt(2.0)) - p;
    const double u = e * 2.5066282746310002 * std::exp(x * x / 2);
    return x - u / (1 + x * u / 2);
}

// Two-sided p-value -> equivalent sigmas (|z| with P(|Z| >= z) = p).
inline constexpr double SmallestP = 1e-300;  // about 37 sigma: smaller p-values underflow, they are not "more"
inline double sigmasFromP(double p)
{
    if (p == 0) p = SmallestP;
    if (!(p > 0)) return NaN;
    if (p >= 1) return 0;
    return -quantile(p / 2);  // the lower tail keeps its precision; 1 - p/2 rounds to 1 for tiny p
}
inline double pFromSigmas(double z) { return std::isfinite(z) ? std::clamp(2 * upperTail(std::abs(z)), SmallestP, 1.0) : NaN; }

enum class Zone { None, Ordinary, WorthALook, Rare, CheckTwice };

// The one sigma ruler of the Lens: < 2 ordinary, 2-3 worth a look, 3-5 rare, >= 5 check twice
// (at 5 sigma, look for a mistake before looking for a discovery).
inline Zone zone(double sigmas)
{
    if (!std::isfinite(sigmas)) return Zone::None;
    const double s = std::abs(sigmas);
    return s < 2 ? Zone::Ordinary : s < 3 ? Zone::WorthALook : s < 5 ? Zone::Rare : Zone::CheckTwice;
}
inline const char* zoneName(Zone z)
{
    switch (z) {
    case Zone::Ordinary: return "ordinary";
    case Zone::WorthALook: return "worth a look";
    case Zone::Rare: return "rare";
    case Zone::CheckTwice: return "check twice";
    case Zone::None: break;
    }
    return "not measurable";
}

struct Comparison {
    double observed = NaN;
    int worlds = 0;               // random worlds measured
    double mean = NaN, spread = NaN;   // of the worlds' values
    double low = NaN, high = NaN;      // 95 % band of the worlds (2.5 % and 97.5 % percentiles)
    int above = 0, below = 0;     // worlds at least as high / at least as low as the observed value
    double p = NaN;               // two-sided empirical p-value, (1 + extreme worlds) / (1 + worlds)
    double sigmas = NaN;          // signed: positive when the observed value is above the worlds
    double floorSigmas = NaN;     // the most sigmas these many worlds could ever show
    bool atFloor = false;         // no world was as extreme: the true sigma may be larger
    Zone zone = Zone::None;
};

inline double percentile(std::vector<double> values, double q)
{
    if (values.empty()) return NaN;
    std::sort(values.begin(), values.end());
    const double at = q * double(values.size() - 1);
    const std::size_t i = std::size_t(at);
    const double f = at - double(i);
    return i + 1 < values.size() ? values[i] * (1 - f) + values[i + 1] * f : values[i];
}

// Where an observed value falls among the values of the null worlds.
inline Comparison compare(double observed, const std::vector<double>& worlds)
{
    Comparison c;
    c.observed = observed;
    c.worlds = int(worlds.size());
    if (!std::isfinite(observed) || c.worlds < MinWorlds) return c;
    for (double v : worlds) if (!std::isfinite(v)) return c;
    double sum = 0;
    for (double v : worlds) sum += v;
    c.mean = sum / c.worlds;
    double squares = 0;
    for (double v : worlds) squares += (v - c.mean) * (v - c.mean);
    c.spread = std::sqrt(squares / (c.worlds - 1));
    c.low = percentile(worlds, 0.025);
    c.high = percentile(worlds, 0.975);
    for (double v : worlds) {
        if (v >= observed) ++c.above;
        if (v <= observed) ++c.below;
    }
    const int extreme = std::min(c.above, c.below);
    c.p = std::min(1.0, 2.0 * double(1 + extreme) / double(1 + c.worlds));
    c.floorSigmas = sigmasFromP(std::min(1.0, 2.0 / double(1 + c.worlds)));
    c.atFloor = extreme == 0;
    const double magnitude = sigmasFromP(c.p);
    c.sigmas = c.above < c.below ? magnitude : c.above > c.below ? -magnitude : 0;
    c.zone = zone(c.sigmas);
    return c;
}

// Shuffle null: the same values in a random order, measured by `statistic` (which reads an order).
inline Comparison shuffleTest(const std::vector<double>& series, const std::function<double(const std::vector<double>&)>& statistic,
                              int worlds = DefaultWorlds, std::uint64_t seed = DefaultSeed)
{
    std::vector<double> values;
    values.reserve(std::size_t(std::max(worlds, 0)));
    Rng rng(seed);
    std::vector<double> world = series;
    for (int i = 0; i < worlds; ++i) {
        shuffle(world, rng);
        values.push_back(statistic(world));
    }
    return compare(statistic(series), values);
}

// The 20 thin curves of a view: a few worlds kept whole so the band can be seen being made.
inline std::vector<std::vector<double>> sampleWorlds(const std::vector<double>& series, int count, std::uint64_t seed = DefaultSeed)
{
    std::vector<std::vector<double>> out;
    Rng rng(seed);
    std::vector<double> world = series;
    for (int i = 0; i < count; ++i) {
        shuffle(world, rng);
        out.push_back(world);
    }
    return out;
}

// Many looks: with 40 views, one "3 sigma" appears by chance. Holm's step-down correction keeps the
// chance of any false alarm under the level for any number of looks; returned sigmas are the adjusted ones.
struct Look {
    std::string name;
    double p = NaN;
    double adjustedP = NaN;
    double adjustedSigmas = NaN;
    Zone zone = Zone::None;
};
inline std::vector<Look> correctLooks(std::vector<Look> looks)
{
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < looks.size(); ++i)
        if (std::isfinite(looks[i].p)) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return looks[a].p < looks[b].p; });
    const double m = double(order.size());
    double running = 0;
    for (std::size_t k = 0; k < order.size(); ++k) {
        Look& look = looks[order[k]];
        running = std::max(running, std::min(1.0, (m - double(k)) * look.p));
        look.adjustedP = running;
        look.adjustedSigmas = sigmasFromP(running);
        look.zone = zone(look.adjustedSigmas);
    }
    return looks;
}

// Statistics that read an order (for the shuffle null).
inline double lagCorrelation(const std::vector<double>& x, std::size_t lag)
{
    if (x.size() < lag + 3) return NaN;
    double mean = 0;
    for (double v : x) mean += v;
    mean /= double(x.size());
    double num = 0, den = 0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        den += (x[i] - mean) * (x[i] - mean);
        if (i + lag < x.size()) num += (x[i] - mean) * (x[i + lag] - mean);
    }
    return den > 0 ? num / den : NaN;
}
inline double longestRunAbove(const std::vector<double>& x, double threshold)
{
    int best = 0, run = 0;
    for (double v : x) {
        run = v > threshold ? run + 1 : 0;
        best = std::max(best, run);
    }
    return best;
}

}  // namespace pgn::science::nulls
