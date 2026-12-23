#pragma once
// Residue maps (study of 9 Dec 2026, step 9): for a modulus q, how the gaps' lower primes p fall in the classes
// p mod q, column by column of g mod q (the next prime is then p + g mod q).
//
// Arithmetic forbids some cells: p and p + g are both prime and larger than q, so neither shares a factor with q.
// Two null models, each giving, for a pair with gap g, the chance of each class p mod q:
// - "allowed" (Hardy-Littlewood, first order; the study's "lengths shuffled inside each allowed class"): uniform
//   among the classes the gap allows;
// - "interior" (the composite interior, the explanation of Lemke Oliver and Soundararajan, 2016): the same, weighted
//   by (1 - c / ln p)^k, where k counts the numbers strictly between p and p + g that could still be prime given
//   p mod q (odd, coprime to q), and c / ln p is their chance of being prime. A class that makes more of the
//   interior composite by itself leaves the gap more room.
// Statistic: a chi-square over the allowed cells, against worlds where every pair's class is redrawn from the
// model; the moduli are several looks at the same pairs, corrected together, model by model.

#include "science/gap_extremes.h"
#include "science/null_models.h"

#include <QString>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <numeric>
#include <utility>
#include <vector>

namespace pgn::science::residues {

inline constexpr std::array<int, 8> Moduli = {3, 4, 5, 7, 8, 11, 12, 30};
inline constexpr int Models = 2;  // 0: allowed classes, 1: with the composite interior
inline constexpr int MinPairs = 30;
inline constexpr std::size_t MaxPairs = 60000;  // more pairs: a seeded sample of this many, said in the packet
inline constexpr std::uint64_t DefaultSeed = 20261209;

// p mod q for an exact decimal; -1 when the text is not a decimal.
inline int residue(const QString& decimal, int q)
{
    if (decimal.isEmpty() || q < 2) return -1;
    int r = 0;
    for (const QChar c : decimal) {
        if (c < '0' || c > '9') return -1;
        r = (r * 10 + (c.unicode() - '0')) % q;
    }
    return r;
}

// ln p for an exact decimal of any length.
inline double lnDecimal(const QString& decimal)
{
    if (decimal.isEmpty()) return std::nan("");
    const int lead = int(std::min<qsizetype>(decimal.size(), 15));
    return std::log(decimal.left(lead).toDouble()) + double(decimal.size() - lead) * std::log(10.0);
}

// The classes p mod q a gap allows: p coprime to q and p + g coprime to q.
inline std::vector<int> allowed(int q, int gapResidue)
{
    std::vector<int> out;
    for (int r = 0; r < q; ++r)
        if (std::gcd(r, q) == 1 && std::gcd((r + gapResidue) % q, q) == 1) out.push_back(r);
    return out;
}

// The chance of each class p mod q for a pair with gap g at height ln p, under a model; zero where forbidden.
inline std::vector<double> classChances(int model, int q, std::uint64_t g, double lnP)
{
    std::vector<double> w(std::size_t(q), 0.0);
    const auto a = allowed(q, int(g % std::uint64_t(q)));
    if (a.empty()) return w;
    // Odd numbers coprime to q: their share of the integers, and their chance of being prime at this height.
    const int m = std::lcm(2, q);
    int coprime = 0;
    for (int n = 0; n < m; ++n) coprime += std::gcd(n, m) == 1;
    const double c = double(m) / double(coprime) / lnP;
    double total = 0;
    for (const int r : a) {
        double v = 1;
        if (model == 1 && c > 0 && c < 1) {
            int k = 0;  // interior candidates: p + 2, p + 4, ..., p + g - 2 coprime to q
            for (std::uint64_t step = 2; step < g; step += 2) k += std::gcd(int((std::uint64_t(r) + step) % std::uint64_t(q)), q) == 1;
            v = std::pow(1 - c, k);
        }
        w[std::size_t(r)] = v;
        total += v;
    }
    for (auto& v : w) v /= total;
    return w;
}

struct Fit {
    std::vector<double> expected;  // per cell, row p mod q, column g mod q
    double chiSquare = std::nan("");
    nulls::Comparison chi;         // against the worlds of this model
    double adjustedSigmas = std::nan("");
    const char* adjustedZone = "";
    int topP = -1, topG = -1;      // the allowed cell furthest from its expectation
    double topZ = std::nan("");    // (observed - expected) / sqrt(expected) there
};

struct Map {
    int q = 0;
    std::vector<int> observed;     // per cell
    std::vector<char> permitted;   // per cell: arithmetic allows it
    int forbiddenObserved = 0;     // pairs in a cell arithmetic forbids: always 0 for real primes above q
    std::array<Fit, Models> fits;
};

struct Result {
    int pairs = 0;                 // pairs used (after the sample, if any)
    int offered = 0;               // pairs given
    int skipped = 0;               // not a decimal, odd gap, or a prime not larger than 30
    bool sampled = false;
    int worlds = 0;
    double lnP = std::nan("");     // mean ln p of the pairs used
    std::vector<Map> maps;
    QString error;
};

inline Result analyse(const std::vector<std::pair<QString, quint64>>& input, int worlds = 199,
                      std::uint64_t seed = DefaultSeed)
{
    Result r;
    r.offered = int(input.size());
    r.worlds = worlds;
    struct Pair {
        QString lower;
        std::uint64_t gap = 0;
    };
    std::vector<Pair> pairs;
    pairs.reserve(input.size());
    for (const auto& [lower, gap] : input) {
        // Small primes can share a factor with q; odd gaps only start at 2.
        if (gap == 0 || gap % 2 || residue(lower, 2) != 1 || (lower.size() <= 2 && lower.toInt() <= 30)) {
            ++r.skipped;
            continue;
        }
        pairs.push_back({lower, gap});
    }
    extremes::Rng pick(seed);
    if (pairs.size() > MaxPairs) {
        nulls::shuffle(pairs, pick);
        pairs.resize(MaxPairs);
        r.sampled = true;
    }
    r.pairs = int(pairs.size());
    if (pairs.empty()) {
        r.error = QStringLiteral("No gap with its lower prime yet.");
        return r;
    }
    if (r.pairs < MinPairs) {
        r.error = QStringLiteral("Only %1 gaps: at least %2 are needed to compare residues with chance.").arg(r.pairs).arg(MinPairs);
        return r;
    }
    // Pairs of the same length share their chances: one mean height per length.
    struct Length {
        int count = 0;
        double lnSum = 0;
    };
    std::map<std::uint64_t, Length> lengths;
    double lnSum = 0;
    for (const auto& pair : pairs) {
        const double l = lnDecimal(pair.lower);
        auto& e = lengths[pair.gap];
        ++e.count;
        e.lnSum += l;
        lnSum += l;
    }
    r.lnP = lnSum / double(pairs.size());

    std::array<std::vector<nulls::Look>, Models> looks;
    for (const int q : Moduli) {
        Map m;
        m.q = q;
        const std::size_t cells = std::size_t(q * q);
        m.observed.assign(cells, 0);
        m.permitted.assign(cells, 0);
        for (int g = 0; g < q; ++g)
            for (const int p : allowed(q, g)) m.permitted[std::size_t(p * q + g)] = 1;
        for (const auto& pair : pairs) {
            const std::size_t i = std::size_t(residue(pair.lower, q) * q + int(pair.gap % std::uint64_t(q)));
            ++m.observed[i];
            if (!m.permitted[i]) ++m.forbiddenObserved;
        }
        for (int model = 0; model < Models; ++model) {
            auto& fit = m.fits[std::size_t(model)];
            fit.expected.assign(cells, 0.0);
            // Cumulative chances per length, for the worlds.
            std::vector<std::pair<int, std::vector<double>>> draws;  // (count, cumulative over p) per length
            std::vector<int> column;                                  // g mod q per length
            for (const auto& [gap, e] : lengths) {
                const auto w = classChances(model, q, gap, e.lnSum / e.count);
                const int g = int(gap % std::uint64_t(q));
                auto cumulative = std::vector<double>(std::size_t(q));
                double s = 0;
                for (int p = 0; p < q; ++p) {
                    fit.expected[std::size_t(p * q + g)] += e.count * w[std::size_t(p)];
                    s += w[std::size_t(p)];
                    cumulative[std::size_t(p)] = s;
                }
                draws.emplace_back(e.count, std::move(cumulative));
                column.push_back(g);
            }
            const auto chi = [&](const std::vector<int>& counts) {
                double s = 0;
                for (std::size_t i = 0; i < cells; ++i) {
                    if (!m.permitted[i] || !(fit.expected[i] > 0)) continue;
                    const double d = counts[i] - fit.expected[i];
                    s += d * d / fit.expected[i];
                }
                return s;
            };
            fit.chiSquare = chi(m.observed);
            auto world = std::vector<double>(std::size_t(worlds));
            auto counts = std::vector<int>(cells);
            for (int w = 0; w < worlds && !extremes::stopping; ++w) {
                std::fill(counts.begin(), counts.end(), 0);
                for (std::size_t k = 0; k < draws.size(); ++k) {
                    const auto& cumulative = draws[k].second;
                    for (int n = 0; n < draws[k].first; ++n) {
                        const double u = pick.uniform() * cumulative.back();
                        const auto p = std::size_t(std::upper_bound(cumulative.begin(), cumulative.end(), u) - cumulative.begin());
                        ++counts[std::min(p, std::size_t(q - 1)) * std::size_t(q) + std::size_t(column[k])];
                    }
                }
                world[std::size_t(w)] = chi(counts);
            }
            fit.chi = nulls::compare(fit.chiSquare, world);
            for (std::size_t i = 0; i < cells; ++i) {
                if (!m.permitted[i] || !(fit.expected[i] > 0)) continue;
                const double z = (m.observed[i] - fit.expected[i]) / std::sqrt(fit.expected[i]);
                if (!std::isfinite(fit.topZ) || std::abs(z) > std::abs(fit.topZ)) {
                    fit.topZ = z;
                    fit.topP = int(i) / q;
                    fit.topG = int(i) % q;
                }
            }
            looks[std::size_t(model)].push_back({"q=" + std::to_string(q), fit.chi.p});
        }
        r.maps.push_back(std::move(m));
    }
    for (int model = 0; model < Models; ++model) {
        const auto corrected = nulls::correctLooks(looks[std::size_t(model)]);
        for (std::size_t i = 0; i < r.maps.size(); ++i) {
            auto& fit = r.maps[i].fits[std::size_t(model)];
            fit.adjustedSigmas = corrected[i].adjustedSigmas;
            fit.adjustedZone = nulls::zoneName(corrected[i].zone);
        }
    }
    return r;
}

}  // namespace pgn::science::residues
