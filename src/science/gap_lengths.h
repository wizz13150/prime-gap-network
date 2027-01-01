#pragma once
// Number Lens, tool "Gap length histogram" (study of 9 Dec 2026, step 9). The question: are the lengths of the
// largest gaps what chance predicts? Two null models, each a full probability for every length h:
//
//   Cramer:    every integer is prime with probability 1/L (L = ln x): P(g = h) = (1/L)(1 - 1/L)^(h-1).
//              It knows nothing of arithmetic, so half of its gaps are odd, which never happens (after 3).
//   Granville: integers with a prime factor <= L are removed first; each survivor is prime with probability
//              rho = 1 / (L prod(1 - 1/p)). P(g = h) is the average, over windows starting at a prime, of
//              [p + h survives] * rho * (1 - rho)^(survivors strictly between). Sampled, seeded.
//
// The data are the gaps each ticket keeps (its largest), so a gap is compared with the model's law of a gap
// GIVEN that it is at least as large as the ticket's completeness level (a published floor, or the smallest
// kept gap, which is itself left out: it is the level, not a free draw).
//
// Statistics, each compared with worlds drawn from Granville (the same tickets, the same levels):
//   - share of the gaps that are multiples of 6 (the sieve by 2 and 3 favours them; Cramer predicts 1 in 6),
//   - mean excess over the level (the exponential law of the tail: Cramer says L),
// plus the histogram in bins of 6 with Granville's expected count and 95 % band, and Cramer's expected count.
// Pure C++, deterministic for a given seed.

#include "science/gap_extremes.h"
#include "science/null_models.h"

#include <QString>

#include <algorithm>
#include <map>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace pgn::science::lengths {

inline constexpr int MinGaps = 30;               // fewer free gaps: no comparison
inline constexpr int MaxLength = 20000;          // longest length the models are computed for
inline constexpr int GranvilleWindows = 4000;    // sampled windows for Granville's law
inline constexpr std::size_t MaxNullGaps = 60000;  // the worlds redraw at most this many gaps (a fixed subsample)
inline constexpr int BinWidth = 6;
inline constexpr std::uint64_t DefaultSeed = 20261209;
using extremes::NaN;

// P(g = h) for h = 0..max (index 0 unused), each law summing to about 1 over all h.
struct Law {
    std::vector<double> p;
    std::vector<double> tail;  // tail[h] = P(g >= h)
    bool empty() const { return p.size() < 3; }
    double atLeast(int h) const { return h < int(tail.size()) ? tail[std::max(h, 1)] : 0.0; }
};

inline Law finish(std::vector<double> p)
{
    Law law;
    law.tail.assign(p.size() + 1, 0.0);
    for (std::size_t h = p.size(); h-- > 1;) law.tail[h] = law.tail[h + 1] + p[h];
    law.tail.resize(p.size());
    law.p = std::move(p);
    return law;
}

inline Law cramerLaw(double lnX, int max)
{
    if (!(lnX > 1) || max < 2) return {};
    std::vector<double> p(std::size_t(max) + 1, 0.0);
    const double q = 1 / lnX;
    for (int h = 1; h <= max; ++h) p[std::size_t(h)] = q * std::exp(double(h - 1) * std::log1p(-q));
    return finish(std::move(p));
}

inline Law granvilleLaw(double lnX, int max, int windows = GranvilleWindows, std::uint64_t seed = DefaultSeed)
{
    const int limit = int(std::floor(lnX));
    if (limit < 2 || max < 2 || windows < 1) return {};
    std::vector<int> primes;
    for (int p = 2; p <= limit; ++p) {
        bool prime = true;
        for (const int q : primes) prime = prime && p % q != 0;
        if (prime) primes.push_back(p);
    }
    double survive = 1;
    for (const int p : primes) survive *= 1 - 1.0 / p;
    const double rho = 1 / (lnX * survive);
    if (!(rho > 0 && rho < 1)) return {};
    std::vector<double> power(std::size_t(max) + 2);
    for (int c = 0; c <= max + 1; ++c) power[std::size_t(c)] = std::exp(double(c) * std::log1p(-rho));
    std::vector<double> sum(std::size_t(max) + 1, 0.0);
    std::vector<char> alive(std::size_t(max) + 1);
    extremes::Rng rng(seed);
    for (int k = 0; k < windows; ++k) {
        std::fill(alive.begin(), alive.end(), 1);
        for (const int p : primes) {
            const int residue = 1 + int(rng.below(std::size_t(p - 1)));  // the prime at the start is not divisible by p
            for (int d = p - residue; d <= max; d += p) alive[std::size_t(d)] = 0;
        }
        int between = 0;  // survivors strictly between the start and p + h
        for (int h = 1; h <= max; ++h) {
            if (alive[std::size_t(h)]) {
                sum[std::size_t(h)] += rho * power[std::size_t(between)];
                ++between;
            }
        }
    }
    for (auto& s : sum) s /= windows;
    return finish(std::move(sum));
}

// One kept gap and the level it was kept above.
struct Draw {
    int gap = 0;
    int level = 0;  // the gap is known to be >= level
};

// The free gaps of each ticket: above a published floor, or above the smallest kept gap (left out).
inline std::vector<Draw> freeGaps(const std::vector<extremes::Ticket>& tickets)
{
    std::vector<Draw> out;
    for (const auto& t : tickets) {
        if (t.gaps.empty()) continue;
        std::vector<double> gaps = t.gaps;
        std::sort(gaps.begin(), gaps.end(), std::greater<>());
        int level = 0;
        std::size_t take = gaps.size();
        if (std::isfinite(t.floor)) {
            level = int(std::ceil(t.floor));
        } else {
            level = int(gaps.back()) + 1;  // strictly above the smallest kept gap
            --take;
        }
        for (std::size_t i = 0; i < take; ++i)
            if (gaps[i] >= level && gaps[i] <= MaxLength) out.push_back({int(gaps[i]), std::max(level, 1)});
    }
    return out;
}

struct Bin {
    int from = 0, to = 0;  // [from, to)
    int observed = 0;
    double granville = NaN, low = NaN, high = NaN;  // expected count and 95 % band of the worlds
    double cramer = NaN;
};

struct Result {
    int gaps = 0;              // free gaps compared
    int nullGaps = 0;          // of which the worlds redraw
    double lnX = NaN;
    int sieveLimit = 0;
    double sixShare = NaN, sixGranville = NaN, sixCramer = NaN;  // share of multiples of 6
    double oddCramer = NaN;                                      // share of odd gaps Cramer expects
    double excess = NaN, excessGranville = NaN, excessCramer = NaN;  // mean gap - level
    std::array<double, 6> residue{}, residueGranville{}, residueCramer{};  // share of the gaps by length mod 6
    nulls::Comparison six, meanExcess;
    std::vector<Bin> bins;
    QString error;
};

// Draws one gap >= level from a law, by its tail: u * P(g >= level) = P(g >= h).
inline int drawAtLeast(const Law& law, int level, extremes::Rng& rng)
{
    const double target = rng.uniform() * law.atLeast(level);
    // tail is decreasing: the largest h with tail[h] >= target.
    int lo = level, hi = int(law.tail.size()) - 1;
    if (law.tail[std::size_t(hi)] >= target) return hi;
    while (hi - lo > 1) {
        const int mid = (lo + hi) / 2;
        (law.tail[std::size_t(mid)] >= target ? lo : hi) = mid;
    }
    return lo;
}

inline Result analyse(const std::vector<extremes::Ticket>& tickets, double lnX, int worlds = 199, std::uint64_t seed = DefaultSeed)
{
    Result r;
    r.lnX = lnX;
    if (!(lnX > 2)) {
        r.error = QStringLiteral("The height of the numbers is unknown.");
        return r;
    }
    auto draws = freeGaps(tickets);
    r.gaps = int(draws.size());
    if (r.gaps < MinGaps) {
        r.error = QStringLiteral("%1 kept gap(s) above their range's level: at least %2 are needed.").arg(r.gaps).arg(MinGaps);
        return r;
    }
    int longest = 0;
    for (const auto& d : draws) longest = std::max(longest, d.gap);
    const int max = std::min(MaxLength, std::max(longest + 40 * int(std::ceil(lnX)), 200));
    const auto granville = granvilleLaw(lnX, max, GranvilleWindows, seed);
    const auto cramer = cramerLaw(lnX, max);
    if (granville.empty() || cramer.empty()) {
        r.error = QStringLiteral("The null models could not be computed at this height.");
        return r;
    }
    r.sieveLimit = int(std::floor(lnX));

    // Expected values, exact for each level; the gaps that share a level are counted together.
    std::map<int, int> levels;
    int observedSix = 0;
    double observedExcess = 0;
    int lowest = MaxLength, highest = 0;
    for (const auto& d : draws) {
        ++levels[d.level];
        observedSix += d.gap % 6 == 0;
        observedExcess += d.gap - d.level;
        lowest = std::min(lowest, d.gap);
        highest = std::max(highest, d.gap);
    }
    double sixG = 0, sixC = 0, oddC = 0, exG = 0, exC = 0, unused = 0;
    const auto expect = [](const Law& law, int level, double weight, double& six, double& odd, double& excess,
                           std::array<double, 6>& residue) {
        const double all = law.atLeast(level);
        if (!(all > 0)) return;
        for (int h = level; h < int(law.p.size()); ++h) {
            const double w = weight * law.p[std::size_t(h)] / all;
            six += (h % 6 == 0) * w;
            odd += (h % 2 == 1) * w;
            excess += (h - level) * w;
            residue[std::size_t(h % 6)] += w;
        }
    };
    for (const auto& [level, count] : levels) {
        expect(granville, level, count, sixG, unused, exG, r.residueGranville);
        expect(cramer, level, count, sixC, oddC, exC, r.residueCramer);
    }
    for (const auto& d : draws) r.residue[std::size_t(d.gap % 6)] += 1;
    const double n = double(draws.size());
    r.sixShare = observedSix / n;
    r.sixGranville = sixG / n;
    r.sixCramer = sixC / n;
    r.oddCramer = oddC / n;
    r.excess = observedExcess / n;
    r.excessGranville = exG / n;
    r.excessCramer = exC / n;
    for (std::size_t k = 0; k < 6; ++k) {
        r.residue[k] /= n;
        r.residueGranville[k] /= n;
        r.residueCramer[k] /= n;
    }

    // Bins of 6 from the shortest gap to the longest, whatever their number: a limit of 80 put the gap 1666 of the chain in
    // the bin 1614 to 1619 (1 Jan 2027). The last one also holds what the models expect beyond the longest gap.
    const int first = lowest - lowest % BinWidth;
    const int binCount = (highest - first) / BinWidth + 1;
    r.bins.resize(std::size_t(binCount));
    for (int b = 0; b < binCount; ++b) r.bins[std::size_t(b)] = {first + b * BinWidth, first + (b + 1) * BinWidth, 0, 0, NaN, NaN, 0};
    const auto binOf = [&](int g) { return std::min(binCount - 1, (g - first) / BinWidth); };
    for (const auto& d : draws) ++r.bins[std::size_t(binOf(d.gap))].observed;
    for (const auto& [level, count] : levels) {
        const double allG = granville.atLeast(level), allC = cramer.atLeast(level);
        for (int h = std::max(level, first); h < int(granville.p.size()); ++h) {
            auto& bin = r.bins[std::size_t(binOf(h))];
            if (allG > 0) bin.granville += count * granville.p[std::size_t(h)] / allG;
            if (allC > 0) bin.cramer += count * cramer.p[std::size_t(h)] / allC;
        }
    }

    // Worlds: the same levels, gaps redrawn from Granville (a fixed subsample when there are many).
    std::vector<Draw> sample = draws;
    if (sample.size() > MaxNullGaps) {
        extremes::Rng pick(seed);
        nulls::shuffle(sample, pick);
        sample.resize(MaxNullGaps);
    }
    r.nullGaps = int(sample.size());
    const double scale = n / double(sample.size());
    std::vector<double> sixWorlds, excessWorlds;
    auto binWorlds = std::vector<std::vector<double>>(std::size_t(binCount));
    extremes::Rng rng(seed ^ 0x6A09E667F3BCC909ULL);
    for (int w = 0; w < worlds; ++w) {
        int six = 0;
        double excess = 0;
        std::vector<int> counts(std::size_t(binCount), 0);
        for (const auto& d : sample) {
            const int g = drawAtLeast(granville, d.level, rng);
            six += g % 6 == 0;
            excess += g - d.level;
            if (g >= first) ++counts[std::size_t(binOf(g))];
        }
        sixWorlds.push_back(six / double(sample.size()));
        excessWorlds.push_back(excess / double(sample.size()));
        for (int b = 0; b < binCount; ++b) binWorlds[std::size_t(b)].push_back(counts[std::size_t(b)] * scale);
    }
    r.six = nulls::compare(r.sixShare, sixWorlds);
    r.meanExcess = nulls::compare(r.excess, excessWorlds);
    for (int b = 0; b < binCount; ++b) {
        r.bins[std::size_t(b)].low = nulls::percentile(binWorlds[std::size_t(b)], 0.025);
        r.bins[std::size_t(b)].high = nulls::percentile(binWorlds[std::size_t(b)], 0.975);
    }
    return r;
}

}  // namespace pgn::science::lengths
