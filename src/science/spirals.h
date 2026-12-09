#pragma once
// Ulam & Sacks spirals (study of 9 Dec 2026, step 11): the integers laid on a square spiral (Ulam, 1963) or on the
// spiral r = sqrt(n), angle 2 pi sqrt(n) (Sacks, 1994), primes lit. Primes crowd on some diagonals: each half-diagonal
// of the Ulam spiral follows a quadratic polynomial, and some polynomials (Euler's n^2 + n + 41) take prime values
// unusually often.
//
// Null model: random integers with the density of primes, drawn among the odd numbers only (each odd n kept with
// chance 2 / ln n). Parity matters: every diagonal of the Ulam spiral holds only odd or only even numbers, so a null
// that ignored it would find odd diagonals "rich" for no reason. Statistic: the richest diagonal (primes over their
// expectation, among diagonals with enough odd numbers), against the richest diagonal of each random world.

#include "science/exact_sieve.h"
#include "science/null_models.h"

#include <QString>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <vector>

namespace pgn::science::spirals {

inline constexpr int DefaultSide = 201;
inline constexpr double MinExpected = 6;  // a diagonal is judged only when chance expects at least this many primes
inline constexpr std::uint64_t DefaultSeed = 20261209;

struct Point {
    long long x = 0, y = 0;
};

// Ulam's square spiral, counter-clockwise: 1 at the origin, 2 to its right, 3 above 2, 4 left of 3, ...
inline Point ulam(std::uint64_t n)
{
    if (n <= 1) return {};
    const std::uint64_t root = sieve::isqrt(n - 1);  // ceil((sqrt(n) - 1) / 2) without floating point
    long long k = (long long)((root + 1) / 2);
    if (std::uint64_t(2 * k + 1) * std::uint64_t(2 * k + 1) < n) ++k;
    while (k > 0 && std::uint64_t(2 * k - 1) * std::uint64_t(2 * k - 1) >= n) --k;
    const long long t0 = 2 * k + 1;
    long long m = t0 * t0;
    const long long t = t0 - 1, v = (long long)n;
    if (v >= m - t) return {k - (m - v), -k};
    m -= t;
    if (v >= m - t) return {-k, -k + (m - v)};
    m -= t;
    if (v >= m - t) return {-k + (m - v), k};
    return {k, k - (m - v - t)};
}

// Sacks: radius sqrt(n), angle 2 pi sqrt(n); the perfect squares fall on the positive x axis.
inline std::pair<double, double> sacks(std::uint64_t n)
{
    const double r = std::sqrt(double(n));
    const double turn = r - std::floor(r);  // the angle only needs the fractional turn
    return {r * std::cos(2 * std::numbers::pi * turn), r * std::sin(2 * std::numbers::pi * turn)};
}

struct Line {
    int orientation = 0;  // 0: x - y = offset (rising), 1: x + y = offset (falling)
    long long offset = 0;
    int odd = 0, primes = 0;
    double expected = 0;
    double ratio() const { return expected > 0 ? primes / expected : 0; }
    std::vector<std::uint64_t> numbers;  // the smallest numbers on the line, in order
};

struct Result {
    std::uint64_t start = 0, end = 0;  // the cells hold start .. end
    int side = 0, half = 0, minGap = 0, worlds = 0;
    std::vector<std::uint64_t> primes, gapStarts, randomWorld;  // gapStarts: primes followed by a gap of minGap or more
    std::vector<Line> richest;                                   // the 5 richest judged diagonals
    double best = 0;                                             // the richest ratio
    std::vector<double> worldBest;
    nulls::Comparison c;
    QString error;
};

inline Result analyse(std::uint64_t start = 1, int side = DefaultSide, int worlds = 199, std::uint64_t seed = DefaultSeed)
{
    Result r;
    r.start = start;
    r.side = side | 1;
    r.half = r.side / 2;
    r.worlds = worlds;
    const std::uint64_t cells = std::uint64_t(r.side) * std::uint64_t(r.side);
    r.end = start + cells - 1;
    const double mid = std::log(double(start) + double(cells) / 2);
    r.minGap = 2 * int(std::lround(1.15 * mid));
    std::vector<char> isPrime(std::size_t(cells), 0);
    std::uint64_t previous = 0;
    sieve::forEachPrime(start, r.end + 4000, [&](std::uint64_t p) {
        if (p <= r.end) {
            isPrime[std::size_t(p - start)] = 1;
            r.primes.push_back(p);
        }
        if (previous && p - previous >= std::uint64_t(r.minGap)) r.gapStarts.push_back(previous);
        previous = p;
        return p <= r.end;
    });
    if (r.primes.size() < 50) {
        r.error = QStringLiteral("Too few primes on this spiral.");
        return r;
    }
    // Every cell's line, once.
    const int lines = 2 * r.side - 1;
    std::vector<int> lineOf[2] = {std::vector<int>(std::size_t(cells)), std::vector<int>(std::size_t(cells))};
    std::vector<Line> all[2] = {std::vector<Line>(std::size_t(lines)), std::vector<Line>(std::size_t(lines))};
    std::vector<double> chance(std::size_t(cells), 0.0);
    for (std::uint64_t i = 0; i < cells; ++i) {
        const std::uint64_t n = start + i;
        const auto p = ulam(i + 1);
        const long long d[2] = {p.x - p.y, p.x + p.y};
        for (int o = 0; o < 2; ++o) {
            auto& line = all[o][std::size_t(d[o] + 2 * r.half)];
            line.orientation = o;
            line.offset = d[o];
            lineOf[o][std::size_t(i)] = int(d[o] + 2 * r.half);
            if (line.numbers.size() < 8) line.numbers.push_back(n);
            if (n % 2 == 1 && n >= 3) {
                chance[std::size_t(i)] = std::min(1.0, 2 / std::log(double(n)));
                ++line.odd;
                line.expected += chance[std::size_t(i)];
                line.primes += isPrime[std::size_t(i)];
            }
        }
    }
    const auto richest = [&](const std::vector<int>& counts0, const std::vector<int>& counts1) {
        double best = 0;
        for (int o = 0; o < 2; ++o)
            for (int l = 0; l < lines; ++l) {
                const auto& line = all[o][std::size_t(l)];
                if (line.expected < MinExpected) continue;
                best = std::max(best, (o ? counts1 : counts0)[std::size_t(l)] / line.expected);
            }
        return best;
    };
    std::vector<int> real[2] = {std::vector<int>(std::size_t(lines), 0), std::vector<int>(std::size_t(lines), 0)};
    for (int o = 0; o < 2; ++o)
        for (int l = 0; l < lines; ++l) real[o][std::size_t(l)] = all[o][std::size_t(l)].primes;
    r.best = richest(real[0], real[1]);
    std::vector<Line> judged;
    for (int o = 0; o < 2; ++o)
        for (const auto& line : all[o])
            if (line.expected >= MinExpected) judged.push_back(line);
    std::sort(judged.begin(), judged.end(), [](const Line& a, const Line& b) { return a.ratio() > b.ratio(); });
    judged.resize(std::min<std::size_t>(judged.size(), 5));
    r.richest = judged;
    extremes::Rng rng(seed);
    for (int w = 0; w < worlds; ++w) {
        std::vector<int> counts[2] = {std::vector<int>(std::size_t(lines), 0), std::vector<int>(std::size_t(lines), 0)};
        for (std::uint64_t i = 0; i < cells; ++i) {
            if (!(chance[std::size_t(i)] > 0) || rng.uniform() >= chance[std::size_t(i)]) continue;
            if (w == 0) r.randomWorld.push_back(start + i);
            ++counts[0][std::size_t(lineOf[0][std::size_t(i)])];
            ++counts[1][std::size_t(lineOf[1][std::size_t(i)])];
        }
        r.worldBest.push_back(richest(counts[0], counts[1]));
    }
    r.c = nulls::compare(r.best, r.worldBest);
    return r;
}

}  // namespace pgn::science::spirals
