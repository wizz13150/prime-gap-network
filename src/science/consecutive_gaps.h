#pragma once
// Gap after gap and Three gaps in a row (study of 9 Dec 2026, step 11): what one gap says about the next, on every
// prime of a window of the exact sieve (the 100 pairs a report keeps are its largest, never consecutive).
//
// - Last digits (Lemke Oliver and Soundararajan, 2016): consecutive primes repeat their residue mod q less often than
//   chance. Two models: "independent" (the same residues shuffled: any order as likely) and "from the gap lengths"
//   (each prime's next residue drawn with the window's gap lengths, ignoring the prime itself), which shows how much
//   the bias owes to small gaps simply being common.
// - Gap after gap: the matrix of (gap, next gap). Arithmetic empties whole cells: above 3, a prime is 1 or 2 mod 3, so
//   two consecutive gaps both 2 mod 3 (or both 1 mod 3) are impossible. Shuffled gaps fill those cells.
// - Three gaps in a row: the same rule along three gaps (the non-zero residues of the gaps mod 3 alternate), whole
//   planes of the cube that real triplets never touch.
// Only primes above 5 are used, so that every modulus here sees primes coprime to it.

#include "science/exact_sieve.h"
#include "science/null_models.h"

#include <QString>

#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <string>
#include <vector>

namespace pgn::science::consecutive {

inline constexpr int MaxGap = 72;      // gap matrix: gaps 2 .. 72
inline constexpr int Bins = MaxGap / 2;
inline constexpr int MaxTripleGap = 36;  // triplets: gaps 2 .. 36 each
inline constexpr std::array<int, 3> Moduli = {3, 4, 10};
inline constexpr std::uint64_t DefaultSeed = 20261209;
inline constexpr std::uint64_t DefaultWidth = 10000000;

inline std::vector<int> classesOf(int q)
{
    std::vector<int> out;
    for (int a = 1; a < q; ++a)
        if (std::gcd(a, q) == 1) out.push_back(a);
    return out;
}

// The non-zero residues mod 3 of consecutive gaps must alternate: p is 1 or 2 mod 3, a gap 1 mod 3 moves it from 1
// to 2, a gap 2 mod 3 from 2 to 1, a gap 0 mod 3 keeps it. True when a run of gaps could follow each other above 3.
inline bool admissibleMod3(const std::vector<int>& gaps)
{
    int last = 0;
    for (const int g : gaps) {
        const int r = g % 3;
        if (r == 0) continue;
        if (r == last) return false;
        last = r;
    }
    return true;
}

struct Transition {
    int q = 0;
    std::vector<int> classes;
    std::vector<std::vector<double>> observed, independent, fromGaps;
    double same = 0, sameIndependent = 0, sameFromGaps = 0;  // share of pairs whose two primes share their residue
    nulls::Comparison c;                                       // `same` against shuffled residues
    double adjustedSigmas = std::nan("");
    const char* adjustedZone = "";
};

struct Verdict {
    nulls::Comparison c;
    double adjustedSigmas = std::nan("");
    const char* adjustedZone = "";
};

struct Result {
    std::uint64_t start = 0, width = 0;
    std::uint64_t primes = 0, first = 0, last = 0;
    int worlds = 0;
    std::vector<double> gapCounts;  // gaps 2 .. MaxGap, index g / 2 - 1
    double longerGaps = 0;          // gaps above MaxGap
    std::vector<Transition> transitions;
    std::vector<std::vector<double>> pairs;     // (gap, next gap), both <= MaxGap
    double pairTotal = 0, pairsForbidden = 0, pairsForbiddenShuffled = 0;
    double triplesTotal = 0, triplesForbidden = 0, triplesForbiddenShuffled = 0;
    std::map<std::array<int, 3>, double> triples;  // (g1, g2, g3), each <= MaxTripleGap
    std::map<std::array<int, 3>, std::uint64_t> firstTriples;  // the prime before the first of each
    double lag1 = std::nan(""), sameGap = std::nan(""), sameGapShuffled = std::nan("");
    Verdict lag1Verdict, sameGapVerdict, forbiddenPairs, forbiddenTriples;
    QString error;
};

inline Result analyse(std::uint64_t start, std::uint64_t width = DefaultWidth, int worlds = 199, std::uint64_t seed = DefaultSeed)
{
    Result r;
    r.start = start;
    r.width = width;
    r.worlds = worlds;
    std::vector<std::uint64_t> primes;
    sieve::forEachPrime(std::max<std::uint64_t>(start, 7), start + width, [&](std::uint64_t p) {
        primes.push_back(p);
        return true;
    });
    r.primes = primes.size();
    if (primes.size() < 1000) {
        r.error = QStringLiteral("Too few primes in this window.");
        return r;
    }
    r.first = primes.front();
    r.last = primes.back();
    std::vector<int> gaps;
    gaps.reserve(primes.size() - 1);
    for (std::size_t i = 1; i < primes.size(); ++i) gaps.push_back(int(primes[i] - primes[i - 1]));
    const double n = double(gaps.size());
    r.gapCounts.assign(std::size_t(Bins), 0.0);
    std::map<int, double> distribution;
    for (const int g : gaps) {
        distribution[g] += 1;
        if (g <= MaxGap) r.gapCounts[std::size_t(g / 2 - 1)] += 1;
        else r.longerGaps += 1;
    }
    extremes::Rng rng(seed);

    // Last digits and other residues.
    std::vector<nulls::Look> looks;
    for (const int q : Moduli) {
        Transition t;
        t.q = q;
        t.classes = classesOf(q);
        const std::size_t k = t.classes.size();
        std::vector<int> index(std::size_t(q), -1);
        for (std::size_t i = 0; i < k; ++i) index[std::size_t(t.classes[i])] = int(i);
        std::vector<int> seq;
        seq.reserve(primes.size());
        for (const auto p : primes) seq.push_back(index[std::size_t(p % std::uint64_t(q))]);
        t.observed.assign(k, std::vector<double>(k, 0.0));
        for (std::size_t i = 1; i < seq.size(); ++i) t.observed[std::size_t(seq[i - 1])][std::size_t(seq[i])] += 1;
        std::vector<double> row(k, 0.0), col(k, 0.0);
        for (std::size_t a = 0; a < k; ++a)
            for (std::size_t b = 0; b < k; ++b) {
                row[a] += t.observed[a][b];
                col[b] += t.observed[a][b];
            }
        t.independent.assign(k, std::vector<double>(k, 0.0));
        t.fromGaps.assign(k, std::vector<double>(k, 0.0));
        for (std::size_t a = 0; a < k; ++a) {
            std::vector<double> w(k, 0.0);
            for (const auto& [g, c] : distribution) {
                const int b = index[std::size_t((t.classes[a] + g) % q)];
                if (b >= 0) w[std::size_t(b)] += c;  // a gap that would land on a multiple of a factor of q is left out
            }
            double total = 0;
            for (const double v : w) total += v;
            for (std::size_t b = 0; b < k; ++b) {
                t.independent[a][b] = row[a] * col[b] / n;
                t.fromGaps[a][b] = total > 0 ? row[a] * w[b] / total : 0;
            }
        }
        for (std::size_t a = 0; a < k; ++a) {
            t.same += t.observed[a][a] / n;
            t.sameIndependent += t.independent[a][a] / n;
            t.sameFromGaps += t.fromGaps[a][a] / n;
        }
        std::vector<double> world;
        std::vector<int> shuffled = seq;
        for (int w = 0; w < worlds; ++w) {
            nulls::shuffle(shuffled, rng);
            double same = 0;
            for (std::size_t i = 1; i < shuffled.size(); ++i) same += shuffled[i] == shuffled[i - 1];
            world.push_back(same / n);
        }
        t.c = nulls::compare(t.same, world);
        looks.push_back({"mod " + std::to_string(q), t.c.p});
        r.transitions.push_back(std::move(t));
    }

    // Gap after gap, and three in a row.
    r.pairs.assign(std::size_t(Bins), std::vector<double>(std::size_t(Bins), 0.0));
    const auto forbiddenPair = [](int a, int b) { return a % 3 != 0 && a % 3 == b % 3; };
    const auto forbiddenTriple = [](int a, int b, int c) {  // admissibleMod3 without building a vector
        int last = 0;
        for (const int g : {a, b, c}) {
            if (g % 3 == 0) continue;
            if (g % 3 == last) return true;
            last = g % 3;
        }
        return false;
    };
    double same = 0;
    for (std::size_t i = 1; i < gaps.size(); ++i) {
        const int a = gaps[i - 1], b = gaps[i];
        same += a == b;
        if (a <= MaxGap && b <= MaxGap) {
            r.pairs[std::size_t(a / 2 - 1)][std::size_t(b / 2 - 1)] += 1;
            r.pairTotal += 1;
            r.pairsForbidden += forbiddenPair(a, b);
        }
        if (i + 1 < gaps.size()) {
            const int c = gaps[i + 1];
            if (a <= MaxTripleGap && b <= MaxTripleGap && c <= MaxTripleGap) {
                r.triples[{a, b, c}] += 1;
                r.firstTriples.try_emplace({a, b, c}, primes[i - 1]);
                r.triplesTotal += 1;
                r.triplesForbidden += forbiddenTriple(a, b, c);
            }
        }
    }
    r.sameGap = same / (n - 1);
    r.lag1 = nulls::lagCorrelation(std::vector<double>(gaps.begin(), gaps.end()), 1);
    std::vector<double> lagWorlds, sameWorlds, pairWorlds, tripleWorlds;
    std::vector<int> shuffled = gaps;
    for (int w = 0; w < worlds; ++w) {
        nulls::shuffle(shuffled, rng);
        double s = 0, pf = 0, pt = 0, tf = 0, tt = 0;
        for (std::size_t i = 1; i < shuffled.size(); ++i) {
            const int a = shuffled[i - 1], b = shuffled[i];
            s += a == b;
            if (a <= MaxGap && b <= MaxGap) {
                pt += 1;
                pf += forbiddenPair(a, b);
            }
            if (i + 1 < shuffled.size() && a <= MaxTripleGap && b <= MaxTripleGap && shuffled[i + 1] <= MaxTripleGap) {
                tt += 1;
                tf += forbiddenTriple(a, b, shuffled[i + 1]);
            }
        }
        sameWorlds.push_back(s / (n - 1));
        pairWorlds.push_back(pt > 0 ? pf / pt : 0);
        tripleWorlds.push_back(tt > 0 ? tf / tt : 0);
        lagWorlds.push_back(nulls::lagCorrelation(std::vector<double>(shuffled.begin(), shuffled.end()), 1));
    }
    double meanPairs = 0, meanTriples = 0, meanSame = 0;
    for (int w = 0; w < worlds; ++w) {
        meanPairs += pairWorlds[std::size_t(w)] / worlds;
        meanTriples += tripleWorlds[std::size_t(w)] / worlds;
        meanSame += sameWorlds[std::size_t(w)] / worlds;
    }
    r.pairsForbiddenShuffled = meanPairs * r.pairTotal;
    r.triplesForbiddenShuffled = meanTriples * r.triplesTotal;
    r.sameGapShuffled = meanSame;
    r.lag1Verdict.c = nulls::compare(r.lag1, lagWorlds);
    r.sameGapVerdict.c = nulls::compare(r.sameGap, sameWorlds);
    r.forbiddenPairs.c = nulls::compare(r.pairTotal > 0 ? r.pairsForbidden / r.pairTotal : 0, pairWorlds);
    r.forbiddenTriples.c = nulls::compare(r.triplesTotal > 0 ? r.triplesForbidden / r.triplesTotal : 0, tripleWorlds);
    looks.push_back({"lag1", r.lag1Verdict.c.p});
    looks.push_back({"same", r.sameGapVerdict.c.p});
    looks.push_back({"pairs", r.forbiddenPairs.c.p});
    looks.push_back({"triples", r.forbiddenTriples.c.p});
    looks = nulls::correctLooks(looks);
    for (std::size_t i = 0; i < r.transitions.size(); ++i) {
        r.transitions[i].adjustedSigmas = looks[i].adjustedSigmas;
        r.transitions[i].adjustedZone = nulls::zoneName(looks[i].zone);
    }
    Verdict* verdicts[] = {&r.lag1Verdict, &r.sameGapVerdict, &r.forbiddenPairs, &r.forbiddenTriples};
    for (std::size_t i = 0; i < 4; ++i) {
        verdicts[i]->adjustedSigmas = looks[r.transitions.size() + i].adjustedSigmas;
        verdicts[i]->adjustedZone = nulls::zoneName(looks[r.transitions.size() + i].zone);
    }
    return r;
}

}  // namespace pgn::science::consecutive
