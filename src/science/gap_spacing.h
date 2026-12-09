#pragma once
// Spacing of large gaps (study of 9 Dec 2026, step 11): do the large gaps of a ticket cluster, or keep apart?
//
// Each ticket gives the positions of its large gaps (the published ones above the chain's threshold, or the 100
// largest a report keeps), as fractions of the ticket. Between neighbours, the spacing times the number of gaps
// averages about 1. Null model (Poisson): the same number of positions drawn uniformly in each ticket; then spacings
// are close to exponential. Statistics: the spread of the spacings (coefficient of variation: 1 for Poisson, more
// when gaps cluster, less when they keep apart) and the share of very short spacings (under a tenth of the mean).

#include "science/gap_extremes.h"
#include "science/null_models.h"

#include <QString>

#include <algorithm>
#include <cmath>
#include <vector>

namespace pgn::science::spacing {

inline constexpr int MinPerTicket = 3;
inline constexpr int MinSpacings = 30;
inline constexpr int Bins = 20;              // log bins of the normalised spacing
inline constexpr double BinLow = 0.01, BinHigh = 10.0;
inline constexpr double Short = 0.1;
inline constexpr std::uint64_t DefaultSeed = 20261209;

inline int binOf(double x)
{
    if (!(x > 0)) return 0;
    const double t = std::log(x / BinLow) / std::log(BinHigh / BinLow) * Bins;
    return std::clamp(int(std::floor(t)), 0, Bins - 1);
}
inline double binEdge(int i) { return BinLow * std::pow(BinHigh / BinLow, double(i) / Bins); }

// Normalised spacings of one ticket: sorted positions in [0, 1), spacings between neighbours times their count.
inline std::vector<double> normalised(std::vector<double> positions)
{
    std::vector<double> out;
    if (positions.size() < std::size_t(MinPerTicket)) return out;
    std::sort(positions.begin(), positions.end());
    const double k = double(positions.size());
    for (std::size_t i = 1; i < positions.size(); ++i) out.push_back((positions[i] - positions[i - 1]) * k);
    return out;
}

struct Stats {
    double cv = std::nan(""), shortShare = std::nan(""), mean = std::nan("");
    std::vector<double> histogram;  // share of spacings per bin
};
inline Stats measure(const std::vector<double>& x)
{
    Stats s;
    s.histogram.assign(std::size_t(Bins), 0.0);
    if (x.empty()) return s;
    double m = 0, v = 0, small = 0;
    for (const double a : x) {
        m += a;
        small += a < Short;
        s.histogram[std::size_t(binOf(a))] += 1.0 / double(x.size());
    }
    m /= double(x.size());
    for (const double a : x) v += (a - m) * (a - m);
    v /= double(std::max<std::size_t>(x.size() - 1, 1));
    s.mean = m;
    s.cv = m > 0 ? std::sqrt(v) / m : std::nan("");
    s.shortShare = small / double(x.size());
    return s;
}

struct Verdict {
    nulls::Comparison c;
    double adjustedSigmas = std::nan("");
    const char* adjustedZone = "";
};

struct Result {
    int tickets = 0, offered = 0, spacings = 0, worlds = 0;
    double meanPerTicket = std::nan("");
    Stats observed;
    std::vector<double> expected, low, high;  // histogram of the Poisson worlds: mean and 95 % band
    double poissonCv = std::nan(""), poissonShort = std::nan("");
    Verdict cv, shortShare;
    QString error;
};

inline Result analyse(const std::vector<std::vector<double>>& tickets, int worlds = 199, std::uint64_t seed = DefaultSeed)
{
    Result r;
    r.offered = int(tickets.size());
    r.worlds = worlds;
    std::vector<std::size_t> sizes;
    std::vector<double> pooled;
    for (const auto& t : tickets) {
        const auto x = normalised(t);
        if (x.empty()) continue;
        sizes.push_back(t.size());
        pooled.insert(pooled.end(), x.begin(), x.end());
    }
    r.tickets = int(sizes.size());
    r.spacings = int(pooled.size());
    if (r.spacings < MinSpacings) {
        r.error = r.tickets ? QStringLiteral("Only %1 spacings: at least %2 are needed.").arg(r.spacings).arg(MinSpacings)
                            : QStringLiteral("No ticket with at least %1 large gaps yet.").arg(MinPerTicket);
        return r;
    }
    double total = 0;
    for (const auto k : sizes) total += double(k);
    r.meanPerTicket = total / double(sizes.size());
    r.observed = measure(pooled);
    extremes::Rng rng(seed);
    std::vector<double> cvs, shorts;
    auto perBin = std::vector<std::vector<double>>(std::size_t(Bins));
    for (int w = 0; w < worlds; ++w) {
        std::vector<double> world;
        world.reserve(pooled.size());
        for (const auto k : sizes) {
            std::vector<double> u(k);
            for (auto& v : u) v = rng.uniform();
            const auto x = normalised(std::move(u));
            world.insert(world.end(), x.begin(), x.end());
        }
        const auto s = measure(world);
        cvs.push_back(s.cv);
        shorts.push_back(s.shortShare);
        for (int b = 0; b < Bins; ++b) perBin[std::size_t(b)].push_back(s.histogram[std::size_t(b)]);
    }
    for (int b = 0; b < Bins; ++b) {
        const auto& v = perBin[std::size_t(b)];
        double m = 0;
        for (const double a : v) m += a / double(v.size());
        r.expected.push_back(m);
        r.low.push_back(nulls::percentile(v, 0.025));
        r.high.push_back(nulls::percentile(v, 0.975));
    }
    double mc = 0, ms = 0;
    for (int w = 0; w < worlds; ++w) {
        mc += cvs[std::size_t(w)] / worlds;
        ms += shorts[std::size_t(w)] / worlds;
    }
    r.poissonCv = mc;
    r.poissonShort = ms;
    r.cv.c = nulls::compare(r.observed.cv, cvs);
    r.shortShare.c = nulls::compare(r.observed.shortShare, shorts);
    auto looks = nulls::correctLooks({{"cv", r.cv.c.p}, {"short", r.shortShare.c.p}});
    r.cv.adjustedSigmas = looks[0].adjustedSigmas;
    r.cv.adjustedZone = nulls::zoneName(looks[0].zone);
    r.shortShare.adjustedSigmas = looks[1].adjustedSigmas;
    r.shortShare.adjustedZone = nulls::zoneName(looks[1].zone);
    return r;
}

}  // namespace pgn::science::spacing
