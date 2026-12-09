#pragma once
// Jumping champions (study of 9 Dec 2026, step 9): the most common gap between consecutive primes up to x.
// Exact data: a sieve, with counts by gap length at log-spaced heights. Null model: Hardy-Littlewood, first
// order: N(x, d) ~ S(d) * integral from 2 to x of exp(-d / ln t) / ln^2 t dt, where S(d) is the singular
// series 2 C2 prod_{p | d, p > 2} (p - 1) / (p - 2). Its champion at height x maximises S(d) exp(-d / ln x),
// which crowns the primorials 6, 30, 210, 2310 in turn (Odlyzko, Rubinstein and Wolf, 1999).
//
// PGN reports keep only the largest gaps of each ticket, so the champion cannot be read from them: the view
// places the height of your tickets on the prediction instead.

#include <QString>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace pgn::science::champions {

inline constexpr int MaxLength = 60;                       // lengths 2, 4, ..., 60 are counted one by one
inline constexpr int Lengths = MaxLength / 2;
inline constexpr std::uint64_t MinLimit = 1000;
inline constexpr std::uint64_t MaxLimit = 400'000'000;
inline constexpr std::uint64_t AppLimit = 100'000'000;     // what Horizon sieves when the view opens
inline constexpr double TwinConstant = 0.66016181584686957;  // C2

inline double singular(int d)
{
    if (d <= 0 || d % 2) return 0;
    double s = 2 * TwinConstant;
    int n = d;
    while (n % 2 == 0) n /= 2;
    for (int p = 3; p * p <= n; p += 2) {
        if (n % p) continue;
        s *= double(p - 1) / double(p - 2);
        while (n % p == 0) n /= p;
    }
    if (n > 1) s *= double(n - 1) / double(n - 2);
    return s;
}

// The number of gaps of length d between consecutive primes up to x, by Hardy-Littlewood (first order).
// Integrated in u = ln t by Simpson's rule.
inline double predictedCount(int d, double x)
{
    if (!(x > 2) || d <= 0) return 0;
    const double a = std::log(2.0), b = std::log(x);
    const int steps = 2 * std::max(50, int((b - a) * 40));
    const double h = (b - a) / steps;
    const auto f = [d](double u) { return std::exp(u - d / u) / (u * u); };
    double sum = f(a) + f(b);
    for (int i = 1; i < steps; ++i) sum += f(a + i * h) * (i % 2 ? 4 : 2);
    return singular(d) * sum * h / 3;
}

// The predicted champion at height ln x: the even d up to 30030 that maximises S(d) exp(-d / ln x).
inline int predictedChampion(double lnX)
{
    static const std::vector<double> logS = [] {
        std::vector<double> t(30030 / 2 + 1, 0);
        for (int d = 2; d <= 30030; d += 2) t[std::size_t(d / 2)] = std::log(singular(d));
        return t;
    }();
    int best = 2;
    double top = -std::numeric_limits<double>::infinity();
    for (int d = 2; d <= 30030; d += 2) {
        const double v = logS[std::size_t(d / 2)] - d / lnX;
        if (v > top + 1e-12) {
            top = v;
            best = d;
        }
    }
    return best;
}

struct Transition {
    int from = 0, to = 0;
    double lnX = 0;  // where `to` overtakes `from`: S(to) exp(-to / L) = S(from) exp(-from / L)
};

// Champions of the prediction from ln x = 2 to maxLnX. Each change is found on a grid, then placed exactly.
inline std::vector<Transition> transitions(double maxLnX = 50000)
{
    std::vector<Transition> out;
    int current = predictedChampion(2);
    for (double l = 2; l < maxLnX; l *= 1.01) {
        const int next = predictedChampion(l * 1.01);
        if (next == current) continue;
        out.push_back({current, next, (next - current) / std::log(singular(next) / singular(current))});
        current = next;
    }
    return out;
}

struct Checkpoint {
    double x = 0;
    std::uint64_t primes = 0;                // primes up to x
    std::vector<std::uint64_t> counts;       // gaps of length 2, 4, ..., MaxLength between consecutive odd primes
    std::vector<double> predicted;           // Hardy-Littlewood for the same lengths
    std::vector<int> champions;              // most common lengths (ties kept), among all gaps
    int predictedChampion = 0;
};

struct Result {
    std::uint64_t limit = 0;
    std::uint64_t primes = 0;
    std::uint64_t longer = 0;                // gaps longer than MaxLength up to the limit
    std::vector<Checkpoint> checkpoints;
    std::vector<Transition> transitions;
    double yourLnX = std::numeric_limits<double>::quiet_NaN();
    int yourChampion = 0;
    QString error;
};

// Heights 100, 100 * 10^(1/steps), ... up to the limit, which is always the last one.
inline std::vector<double> heights(std::uint64_t limit, int perDecade = 4)
{
    std::vector<double> out;
    for (int i = 0;; ++i) {
        const double x = std::round(100 * std::pow(10.0, double(i) / perDecade));
        if (x >= double(limit)) break;
        out.push_back(x);
    }
    out.push_back(double(limit));
    return out;
}

inline Result analyse(std::uint64_t limit, double yourLnX = std::numeric_limits<double>::quiet_NaN())
{
    Result r;
    r.limit = limit;
    if (limit < MinLimit || limit > MaxLimit) {
        r.error = QStringLiteral("The sieve limit must be between %1 and %2.").arg(MinLimit).arg(MaxLimit);
        return r;
    }
    // Odd numbers only: index i stands for 2 i + 1.
    const std::uint64_t half = limit / 2 + 1;
    std::vector<bool> composite(half, false);
    composite[0] = true;  // 1
    for (std::uint64_t i = 1; (2 * i + 1) * (2 * i + 1) <= limit; ++i)
        if (!composite[i])
            for (std::uint64_t j = (2 * i + 1) * (2 * i + 1) / 2; j < half; j += 2 * i + 1) composite[j] = true;

    const auto at = heights(limit);
    std::vector<std::uint64_t> counts(Lengths, 0);
    std::uint64_t primes = 1;  // 2
    std::uint64_t previous = 0;
    std::size_t next = 0;
    const auto snapshot = [&](double x) {
        Checkpoint c;
        c.x = x;
        c.primes = primes;
        c.counts = counts;
        c.predicted.resize(Lengths);
        for (int k = 0; k < Lengths; ++k) c.predicted[std::size_t(k)] = predictedCount(2 * (k + 1), x);
        std::uint64_t top = 0;
        for (const auto n : counts) top = std::max(top, n);
        if (top > 0)
            for (int k = 0; k < Lengths; ++k)
                if (counts[std::size_t(k)] == top) c.champions.push_back(2 * (k + 1));
        c.predictedChampion = predictedChampion(std::log(x));
        r.checkpoints.push_back(std::move(c));
    };
    for (std::uint64_t i = 1; i < half; ++i) {
        const std::uint64_t n = 2 * i + 1;
        if (n > limit) break;
        while (next < at.size() && double(n) > at[next]) snapshot(at[next++]);
        if (composite[i]) continue;
        ++primes;
        if (previous) {
            const std::uint64_t d = n - previous;
            if (d <= std::uint64_t(MaxLength)) ++counts[std::size_t(d / 2 - 1)];
            else ++r.longer;
        }
        previous = n;
    }
    while (next < at.size()) snapshot(at[next++]);
    r.primes = primes;
    r.transitions = transitions();
    if (std::isfinite(yourLnX) && yourLnX > 1) {
        r.yourLnX = yourLnX;
        r.yourChampion = predictedChampion(yourLnX);
    }
    return r;
}

}  // namespace pgn::science::champions
