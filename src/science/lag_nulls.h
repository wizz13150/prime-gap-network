#pragma once
// Number Lens · Recurrence fingerprint: is a revealed ticket followed by another one at distance k more (or
// less) often than chance would give?
//
// Observed, exactly as the page draws it: over the ticket positions shown (revealed or not), the share of
// revealed tickets i whose position i + k is revealed too, for k = 1..32.
// Null model "Shuffle": the same number of revealed tickets placed at random among the same positions.
// Per distance: the 95 % band of the random shares, and how far the real share is from them in units of
// their spread (normal approximation, so a strong lag is not capped by the number of worlds), then Holm's
// correction for the 32 distances looked at.
// Pure C++, deterministic for a given seed.

#include "science/null_models.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pgn::science::lags {

inline constexpr int MaxLag = 32;
inline constexpr std::size_t MaxPositions = 4096;

inline std::vector<double> shares(const std::vector<std::uint8_t>& mask, int maxLag = MaxLag)
{
    std::vector<double> out;
    for (int k = 1; k <= maxLag && std::size_t(k) < mask.size(); ++k) {
        double both = 0, base = 0;
        for (std::size_t i = 0; i + std::size_t(k) < mask.size(); ++i)
            if (mask[i]) {
                ++base;
                both += mask[i + std::size_t(k)];
            }
        out.push_back(base > 0 ? both / base : 0);
    }
    return out;
}

struct Lag {
    int k = 0;
    nulls::Comparison comparison;  // band from the worlds; sigmas from the worlds' spread
    nulls::Look corrected;
};

struct LagTest {
    std::vector<Lag> lags;
    int revealed = 0, positions = 0;
};

inline LagTest test(const std::vector<std::uint8_t>& mask, int worlds = nulls::DefaultWorlds, std::uint64_t seed = nulls::DefaultSeed)
{
    LagTest out;
    out.positions = int(mask.size());
    for (auto v : mask) out.revealed += v ? 1 : 0;
    if (mask.size() < 3 || mask.size() > MaxPositions || out.revealed < 2 || out.revealed == out.positions) return out;
    const auto observed = shares(mask);
    std::vector<std::vector<double>> random(observed.size());
    nulls::Rng rng(seed);
    auto world = mask;
    for (int w = 0; w < worlds; ++w) {
        nulls::shuffle(world, rng);
        const auto s = shares(world);
        for (std::size_t i = 0; i < s.size(); ++i) random[i].push_back(s[i]);
    }
    std::vector<nulls::Look> looks;
    for (std::size_t i = 0; i < observed.size(); ++i) {
        Lag lag;
        lag.k = int(i) + 1;
        lag.comparison = nulls::compare(observed[i], random[i]);
        auto& c = lag.comparison;
        if (std::isfinite(c.spread) && c.spread > 0) {
            const double z = (c.observed - c.mean) / c.spread;
            c.sigmas = z;
            c.p = nulls::pFromSigmas(z);
            c.atFloor = false;
            c.zone = nulls::zone(z);
        } else {
            c.sigmas = c.p = extremes::NaN;
            c.zone = nulls::Zone::None;
        }
        looks.push_back({std::to_string(lag.k), c.p});
        out.lags.push_back(lag);
    }
    looks = nulls::correctLooks(looks);
    for (std::size_t i = 0; i < out.lags.size(); ++i) {
        out.lags[i].corrected = looks[i];
        if (out.lags[i].comparison.sigmas < 0 && std::isfinite(looks[i].adjustedSigmas))
            out.lags[i].corrected.adjustedSigmas = -looks[i].adjustedSigmas;
    }
    return out;
}

}  // namespace pgn::science::lags
