// Number Lens, Gap after gap and Three gaps in a row (science/consecutive_gaps.h): the exact sieve against a plain one,
// the arithmetic rule, the published counts of Lemke Oliver and Soundararajan, and the verdicts on real windows.
#include "science/consecutive_gaps.h"
#include "science/consecutive_gaps_json.h"

#include <QFile>
#include <QJsonDocument>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace pgn::science;
namespace cg = pgn::science::consecutive;

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL consecutive gaps: %s (after %d checks)\n", why, checks);
        std::exit(1);
    }
}

// Pairs (p mod q, next prime mod q) for the first `count` primes above `above`, each paired with its successor: the
// convention of Lemke Oliver and Soundararajan's tables.
std::vector<std::vector<long long>> published(int q, std::uint64_t above, long long count, std::uint64_t until)
{
    std::vector<std::vector<long long>> m(std::size_t(q), std::vector<long long>(std::size_t(q), 0));
    std::uint64_t previous = 0;
    long long used = 0;
    sieve::forEachPrime(above + 1, until, [&](std::uint64_t p) {
        if (previous) {
            m[std::size_t(previous % std::uint64_t(q))][std::size_t(p % std::uint64_t(q))] += 1;
            if (++used == count) return false;
        }
        previous = p;
        return true;
    });
    need(used == count, "the sieve reached far enough");
    return m;
}
}  // namespace

int main(int argc, char** argv)
{
    // The sieve.
    const auto plain = sieve::primesUpTo(2000000);
    need(plain.size() == 148933, "pi(2 000 000) = 148 933");
    for (const std::uint64_t segment : {std::uint64_t(1000), std::uint64_t(65536), std::uint64_t(1) << 20}) {
        std::vector<std::uint64_t> seg;
        sieve::forEachPrime(0, 2000001, [&](std::uint64_t p) {
            seg.push_back(p);
            return true;
        }, segment);
        need(seg == plain, "segmented sieve = plain sieve, whatever the segment");
    }
    std::vector<std::uint64_t> high;
    sieve::forEachPrime(1000000000000ull, 1000000000000ull + 100, [&](std::uint64_t p) {
        high.push_back(p);
        return true;
    });
    need(high == std::vector<std::uint64_t>{1000000000039ull, 1000000000061ull, 1000000000063ull, 1000000000091ull},
         "the primes just above 10^12");
    need(sieve::isqrt(999999999999999999ull) == 999999999ull && sieve::isqrt(1000000000000000000ull) == 1000000000ull, "integer square root");

    // The rule mod 3.
    need(cg::admissibleMod3({2, 4, 2}) && cg::admissibleMod3({6, 2, 6, 4}) && cg::admissibleMod3({4, 2}), "allowed runs");
    need(!cg::admissibleMod3({2, 2}) && !cg::admissibleMod3({4, 4}) && !cg::admissibleMod3({2, 6, 8}) && !cg::admissibleMod3({4, 12, 10}),
         "forbidden runs: the same non-zero residue twice, zeros in between or not");
    need(cg::classesOf(10) == std::vector<int>{1, 3, 7, 9} && cg::classesOf(3) == std::vector<int>{1, 2}, "classes");

    // Published: Lemke Oliver and Soundararajan (arXiv:1603.03720v4, introduction), the first million primes above 3.
    const auto m3 = published(3, 3, 1000000, 20000000);
    need(m3[1][1] == 215873 && m3[1][2] == 283957 && m3[2][1] == 283957 && m3[2][2] == 216213, "mod 3: the four published counts, exactly");
    if (argc >= 2 && std::string(argv[1]) == "--published") {
        // The first hundred million primes above 5, mod 10 (about 7 seconds). 14 of the 16 published cells agree
        // exactly; (3,3) and (7,1) differ by one, in opposite directions (the paper prints 4 442 562 and 6 373 981).
        const auto m10 = published(10, 5, 100000000, 2100000000);
        const long long want[4][4] = {{4623042, 7429438, 7504612, 5442345},
                                      {6010982, 4442561, 7043695, 7502896},
                                      {6373982, 6755195, 4439355, 7431870},
                                      {7991431, 6372941, 6012739, 4622916}};
        const int digit[4] = {1, 3, 7, 9};
        for (int a = 0; a < 4; ++a)
            for (int b = 0; b < 4; ++b) need(m10[std::size_t(digit[a])][std::size_t(digit[b])] == want[a][b], "mod 10, first 10^8 primes");
        std::printf("mod 10 over the first 10^8 primes: as published, but for (3,3) and (7,1), one apart\n");
    }

    // A real window: from 7 to 10 million.
    const auto low = cg::analyse(7, cg::DefaultWidth, 99);
    need(low.error.isEmpty() && low.primes == 664579 - 3 && low.first == 7 && low.last == 9999991, "primes from 7 below 10^7");
    double gapSum = low.longerGaps;
    for (const double c : low.gapCounts) gapSum += c;
    need(gapSum == double(low.primes - 1), "every gap counted once");
    const auto& ten = low.transitions[2];
    std::printf("from 7: mod 10 same %.4f (independent %.4f, from gap lengths %.4f) %+.1f sigma; forbidden pairs %g (shuffled %.0f), triples %g (%.0f); "
                "lag1 %+.4f (%+.1f sigma); same gap %.4f vs %.4f\n",
                ten.same, ten.sameIndependent, ten.sameFromGaps, ten.c.sigmas, low.pairsForbidden, low.pairsForbiddenShuffled, low.triplesForbidden,
                low.triplesForbiddenShuffled, low.lag1, low.lag1Verdict.c.sigmas, low.sameGap, low.sameGapShuffled);
    need(ten.q == 10 && ten.same < ten.sameIndependent && ten.c.atFloor && ten.c.sigmas < 0, "last digits repeat less than chance");
    need(ten.sameFromGaps < ten.sameIndependent, "the gap lengths alone explain part of it");
    for (const auto& t : low.transitions) {
        double sum = 0, sumIndependent = 0;
        for (std::size_t a = 0; a < t.classes.size(); ++a)
            for (std::size_t b = 0; b < t.classes.size(); ++b) {
                sum += t.observed[a][b];
                sumIndependent += t.independent[a][b];
            }
        need(sum == double(low.primes - 1) && std::abs(sumIndependent - sum) < 1e-6, "transition matrices add up");
    }
    need(low.pairsForbidden == 0 && low.triplesForbidden == 0, "no real pair or triplet breaks the rule mod 3");
    need(low.pairsForbiddenShuffled > 10000 && low.forbiddenPairs.c.atFloor && low.forbiddenTriples.c.atFloor, "shuffled gaps break it all the time");
    need(low.sameGap < low.sameGapShuffled && low.sameGapVerdict.c.atFloor, "equal neighbours are rarer than shuffled");
    need(low.lag1 < 0 && low.lag1Verdict.c.atFloor, "a long gap tends to be followed by a shorter one");

    // Higher up: the bias is smaller (it fades like log log x / log x) but still there.
    const auto up = cg::analyse(1000000000000ull, cg::DefaultWidth, 49);
    const auto& tenUp = up.transitions[2];
    std::printf("from 1e12: %llu primes; mod 10 same %.4f (independent %.4f) %+.1f sigma\n", (unsigned long long)up.primes, tenUp.same,
                tenUp.sameIndependent, tenUp.c.sigmas);
    need(up.primes > 300000 && up.pairsForbidden == 0 && tenUp.same < tenUp.sameIndependent, "from 10^12");
    need(tenUp.sameIndependent - tenUp.same < ten.sameIndependent - ten.same, "the bias shrinks with height");

    // The packet.
    const auto packet = consecutiveFor("1e9", 19);
    if (argc == 3 && std::string(argv[1]) == "--json") {
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(consecutiveFor("7")).toJson(QJsonDocument::Compact));
    }
    need(packet.value("status") == "ready" && packet.value("schema") == "PGN_NUMBER_LENS_CONSECUTIVE_V1", "packet");
    need(packet.value("pairs").toArray().size() == cg::Bins && packet.value("transitions").toArray().size() == 3, "packet arrays");
    need(low.firstTriples.size() == low.triples.size() && low.firstTriples.at({4, 2, 4}) == 7 && low.firstTriples.at({6, 6, 6}) == 251,
         "the first of each triplet: 7, 11, 13, 17 and 251, 257, 263, 269");
    need(packet.value("start") == "1000000000" && packet.value("pairs_forbidden").toDouble() == 0, "packet values");
    need(consecutiveFor("2").value("status") == "unavailable", "only the offered heights");

    std::printf("PASS consecutive gaps: %d checks\n", checks);
    return 0;
}
