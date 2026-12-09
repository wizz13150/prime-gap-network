// Number Lens, "Residue maps" (science/residue_maps.h): residues of exact decimals, the classes a gap allows, the
// empty and short cases, and real primes from an exact sieve, where no pair may fall in a forbidden cell.
#include "science/residue_maps.h"
#include "science/residue_maps_json.h"

#include <QFile>
#include <QJsonDocument>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace pgn::science;
namespace rm = pgn::science::residues;

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL residue maps: %s (after %d checks)\n", why, checks);
        std::exit(1);
    }
}

using Pairs = std::vector<std::pair<QString, quint64>>;

// Consecutive primes between 1 000 000 and 2 000 000 from an exact sieve: every pair, or the 10 largest gaps of
// each block of 20 000.
Pairs realPairs(bool largestOnly)
{
    const int limit = 2000000, width = 20000;
    std::vector<char> composite(limit + 200, 0);
    for (int i = 2; i * i < int(composite.size()); ++i)
        if (!composite[i])
            for (int j = i * i; j < int(composite.size()); j += i) composite[j] = 1;
    Pairs out;
    for (int start = 1000000; start < limit; start += width) {
        std::vector<std::pair<int, int>> block;  // (gap, lower)
        int p = start;
        while (composite[p]) ++p;
        while (p < start + width) {
            int q = p + 1;
            while (composite[q]) ++q;
            block.emplace_back(q - p, p);
            p = q;
        }
        if (largestOnly) {
            std::sort(block.begin(), block.end(), std::greater<>());
            block.resize(10);
        }
        for (const auto& [gap, lower] : block) out.emplace_back(QString::number(lower), quint64(gap));
    }
    return out;
}
}  // namespace

int main(int argc, char** argv)
{
    // Residues of exact decimals, beyond 64 bits as well.
    need(rm::residue("1000003", 7) == 1000003 % 7 && rm::residue("0", 5) == 0 && rm::residue("12a", 5) == -1, "residues");
    need(rm::residue("100000000000000000000000000000000000001", 3) == 2 && rm::residue("100000000000000000000000000000000000001", 4) == 1,
         "residues of a 39-digit number");

    // The classes a gap allows.
    need(rm::allowed(3, 0) == std::vector<int>{1, 2} && rm::allowed(3, 1) == std::vector<int>{1} && rm::allowed(3, 2) == std::vector<int>{2},
         "mod 3: a gap of 2 mod 3 forces p = 2 mod 3");
    need(rm::allowed(30, 0).size() == 8 && rm::allowed(30, 2).size() == 3 && rm::allowed(30, 6).size() == 6, "mod 30");
    need(rm::allowed(4, 1).empty() && rm::allowed(4, 2) == std::vector<int>{1, 3}, "mod 4: no odd gap");

    // Empty, too few, skipped.
    need(rm::analyse({}).error.contains("No gap"), "empty");
    Pairs few;
    for (int i = 0; i < 10; ++i) few.emplace_back(QString::number(1000003 + 2 * i), 6);
    const auto short_ = rm::analyse(few);
    need(short_.error.contains("at least 30") && short_.pairs == 10, "too few");
    const auto odd = rm::analyse({{"1000003", 7}, {"1000004", 6}, {"23", 6}, {"x", 6}});
    need(odd.skipped == 4 && odd.pairs == 0, "odd gap, even prime, small prime, not a decimal: skipped");

    // The largest gaps of real blocks.
    const auto largest = realPairs(true);
    const auto r = rm::analyse(largest, 199);
    need(r.error.isEmpty() && r.pairs == 500 && !r.sampled && r.maps.size() == rm::Moduli.size(), "500 real pairs, every modulus");
    need(std::abs(r.lnP - std::log(1.5e6)) < 0.4, "mean ln p");
    for (const auto& m : r.maps) {
        need(m.observed.size() == std::size_t(m.q * m.q), "q * q cells");
        need(m.forbiddenObserved == 0, "no real pair in a forbidden cell");
        int observed = 0;
        for (const int n : m.observed) observed += n;
        need(observed == 500, "every pair in one cell");
        for (const auto& f : m.fits) {
            double expected = 0, forbidden = 0;
            for (std::size_t i = 0; i < f.expected.size(); ++i) (m.permitted[i] ? expected : forbidden) += f.expected[i];
            need(std::abs(expected - 500) < 1e-6 && forbidden == 0, "each model spreads every pair over allowed cells");
            need(std::abs(f.chi.sigmas) < 3.5 && f.chi.worlds == 199, "the largest gaps' classes look like both models");
        }
        std::printf("largest q=%-2d allowed chi2 %7.2f sigmas %+.2f | interior chi2 %7.2f sigmas %+.2f\n", m.q, m.fits[0].chiSquare,
                    m.fits[0].chi.sigmas, m.fits[1].chiSquare, m.fits[1].chi.sigmas);
    }
    const auto again = rm::analyse(largest, 199);
    need(again.maps[3].fits[1].chi.p == r.maps[3].fits[1].chi.p && again.maps[7].fits[0].chiSquare == r.maps[7].fits[0].chiSquare,
         "same seed, same worlds");
    // The composite interior: for a gap of 6 mod 5, p = 1 makes p + 4 composite by itself, p = 3 makes p + 2, p = 2 none.
    const auto w = rm::classChances(1, 5, 6, std::log(1e6));
    need(w[0] == 0 && w[4] == 0 && w[1] > w[2] && w[3] > w[2] && std::abs(w[1] + w[2] + w[3] - 1) < 1e-12, "the interior weights");
    const auto u = rm::classChances(0, 5, 6, std::log(1e6));
    need(std::abs(u[1] - 1.0 / 3) < 1e-12 && std::abs(u[2] - 1.0 / 3) < 1e-12 && u[4] == 0, "the allowed classes, uniform");

    // Every consecutive pair: more than the cap, so a seeded sample.
    const auto every = realPairs(false);
    const auto big = rm::analyse(every, 99);
    need(big.sampled && big.pairs == int(rm::MaxPairs) && big.offered == int(every.size()), "a seeded sample of 60 000 pairs");
    for (const auto& m : big.maps) {
        need(m.forbiddenObserved == 0, "no forbidden cell among every pair");
        std::printf("every   q=%-2d allowed chi2 %7.2f sigmas %+.2f %s | interior chi2 %7.2f sigmas %+.2f %s\n", m.q, m.fits[0].chiSquare,
                    m.fits[0].chi.sigmas, m.fits[0].adjustedZone, m.fits[1].chiSquare, m.fits[1].chi.sigmas, m.fits[1].adjustedZone);
    }

    // Measured on every consecutive pair (60 000 sampled, 1 to 2 million), kept as facts: the first-order model is
    // beyond every world for 5, 7, 11 and 30; the composite interior explains mod 30 entirely and mod 5 and 11 in
    // part; mod 7 is not explained by it.
    const auto mapOf = [&](int q) -> const rm::Map& {
        for (const auto& m : big.maps)
            if (m.q == q) return m;
        std::exit(2);
    };
    for (const int q : {5, 7, 11, 30}) need(mapOf(q).fits[0].chi.atFloor, "first order: beyond every world");
    need(mapOf(30).fits[1].chiSquare < mapOf(30).fits[0].chiSquare / 5 && std::abs(mapOf(30).fits[1].chi.sigmas) < 3, "mod 30: the interior explains it");
    need(mapOf(5).fits[1].chiSquare < mapOf(5).fits[0].chiSquare * 0.7 && mapOf(11).fits[1].chiSquare < mapOf(11).fits[0].chiSquare * 0.8,
         "mod 5 and 11: the interior explains part of it");
    need(std::abs(mapOf(3).fits[0].chi.sigmas) < 3 && std::abs(mapOf(4).fits[1].chi.sigmas) < 3, "mod 3 and 4: nothing to explain");

    // The packet.
    ExtremeInput input;
    input.pairs = largest;
    const auto packet = residuesFor("own", input, 49);
    if (argc == 3 && std::string(argv[1]) == "--json") {  // for looking at the page with real primes
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(residuesFor("chain", input)).toJson(QJsonDocument::Compact));
    }
    need(packet.value("status") == "ready" && packet.value("label") == OwnReportLabel && packet.value("maps").toArray().size() == int(rm::Moduli.size()),
         "packet");
    const auto three = packet.value("maps").toArray().at(0).toObject();
    need(three.value("q").toInt() == 3 && three.value("cells").toArray().size() == 9 && three.value("forbidden_observed").toInt() == 0 &&
             three.value("fits").toArray().size() == 2, "packet mod 3");
    input.pairs = few;
    need(residuesFor("chain", input).value("status") == "too_few", "packet too few");
    input.pairs.clear();
    need(residuesFor("chain", input).value("status") == "empty", "packet empty");
    input.error = "The chain did not state its ticket grid.";
    need(residuesFor("chain", input).value("status") == "unavailable", "packet unavailable");

    std::printf("PASS residue maps: %d checks\n", checks);
    return 0;
}
