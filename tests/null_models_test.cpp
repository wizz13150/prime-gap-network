// Number Lens null models: reproducible, calibrated, able to find a real signal, honest about many looks.
#include "science/null_models.h"
#include "science/order_nulls.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace pgn::science;
using namespace pgn::science::nulls;

namespace {
void require(bool ok, const std::string& why)
{
    if (!ok) throw std::runtime_error(why);
}
bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }

std::vector<double> noise(std::size_t n, std::uint64_t seed)
{
    Rng rng(seed);
    std::vector<double> x(n);
    for (auto& v : x) v = rng.exponential();
    return x;
}

void normalScale()
{
    require(near(sigmasFromP(0.05), 1.959964, 1e-5), "p 0.05 is 1.96 sigma");
    require(near(sigmasFromP(0.0026998), 3.0, 1e-4), "p 0.0027 is 3 sigma");
    require(near(sigmasFromP(5.733e-7), 5.0, 1e-3), "p 5.7e-7 is 5 sigma");
    for (double z : {0.5, 1.0, 2.0, 3.5, 6.0}) require(near(sigmasFromP(pFromSigmas(z)), z, 1e-6), "round trip at " + std::to_string(z));
    require(zone(1.99) == Zone::Ordinary && zone(-2.0) == Zone::WorthALook && zone(3.0) == Zone::Rare && zone(-5.0) == Zone::CheckTwice,
            "the sigma ruler");
    require(zone(NaN) == Zone::None && std::string(zoneName(Zone::None)) == "not measurable", "no zone without a sigma");
}

void noSigmaWithoutWorlds()
{
    const auto c = compare(3.0, std::vector<double>(MinWorlds - 1, 1.0));
    require(std::isnan(c.sigmas) && std::isnan(c.low) && c.zone == Zone::None, "too few worlds: no band and no sigma");
    const auto d = compare(NaN, std::vector<double>(100, 1.0));
    require(std::isnan(d.sigmas), "no observed value: no sigma");
}

void reproducible()
{
    const auto x = noise(200, 7);
    const auto stat = [](const std::vector<double>& s) { return lagCorrelation(s, 1); };
    const auto a = shuffleTest(x, stat, 499, 42), b = shuffleTest(x, stat, 499, 42), c = shuffleTest(x, stat, 499, 43);
    require(a.p == b.p && a.mean == b.mean && a.low == b.low, "same seed, same worlds");
    require(a.mean != c.mean, "another seed, other worlds");
    const auto w1 = sampleWorlds(x, 20, 5), w2 = sampleWorlds(x, 20, 5);
    require(w1 == w2 && w1.size() == 20, "the 20 thin curves are reproducible");
    auto sorted = x, shuffled = w1[3];
    std::sort(sorted.begin(), sorted.end());
    std::sort(shuffled.begin(), shuffled.end());
    require(sorted == shuffled, "a shuffled world keeps exactly the same values");
}

// Data drawn from the null itself: under 2 sigma in about 95 % of trials.
void calibrated()
{
    const auto stat = [](const std::vector<double>& s) { return lagCorrelation(s, 1); };
    int quiet = 0;
    const int trials = 200;
    for (int t = 0; t < trials; ++t) {
        const auto c = shuffleTest(noise(120, 1000 + t), stat, 199, 77 + t);
        if (std::abs(c.sigmas) < 2) ++quiet;
    }
    std::cout << "null data under 2 sigma: " << quiet << " of " << trials << "\n";
    require(quiet >= int(0.90 * trials) && quiet <= int(0.99 * trials), "calibration: " + std::to_string(quiet) + " of 200 under 2 sigma");
}

// A real signal is found: a slow drift gives a strong lag-1 correlation that shuffling destroys.
void findsSignal()
{
    auto x = noise(200, 11);
    for (std::size_t i = 0; i < x.size(); ++i) x[i] += 2.0 * std::sin(double(i) / 15.0);
    const auto c = shuffleTest(x, [](const std::vector<double>& s) { return lagCorrelation(s, 1); }, 999, 3);
    require(c.sigmas > 3 && c.atFloor && c.zone != Zone::Ordinary, "injected drift found, sigmas " + std::to_string(c.sigmas));
    require(near(c.floorSigmas, sigmasFromP(2.0 / 1000.0), 1e-9) && near(c.sigmas, c.floorSigmas, 1e-9),
            "with 999 worlds the claim stops at the floor, never beyond");
    require(c.observed > c.high, "the observed value is outside the 95 % band");
    // A long run above the median, planted in the middle.
    auto y = noise(300, 12);
    for (std::size_t i = 140; i < 170; ++i) y[i] += 5;
    const auto r = shuffleTest(y, [](const std::vector<double>& s) { return longestRunAbove(s, 1.0); }, 999, 4);
    require(r.sigmas > 3, "planted run found");
}

void manyLooks()
{
    std::vector<Look> looks;
    for (int i = 0; i < 40; ++i) looks.push_back({"view " + std::to_string(i), 0.5});
    looks[7].p = 0.0027;  // a lone "3 sigma" among 40 looks
    const auto out = correctLooks(looks);
    require(near(out[7].adjustedP, 40 * 0.0027, 1e-12), "Holm: smallest p times the number of looks");
    require(out[7].zone == Zone::Ordinary, "a lone 3 sigma among 40 looks is ordinary after correction");
    looks[7].p = 1e-9;
    const auto strong = correctLooks(looks);
    require(strong[7].adjustedSigmas > 5, "a real 6 sigma survives 40 looks");
    std::vector<Look> mixed{{"a", 0.01}, {"b", 0.04}, {"c", NaN}};
    const auto m = correctLooks(mixed);
    require(near(m[0].adjustedP, 0.02, 1e-12) && near(m[1].adjustedP, 0.04, 1e-12) && std::isnan(m[2].adjustedP),
            "Holm step-down, unmeasurable looks left out");
}

// Numerical and chain order: the page's formula, and the shuffle null on it.
void chainOrder()
{
    require(orders::spearman({1, 2, 3, 4, 5}) == 1, "same order: rho 1");
    require(orders::spearman({5, 4, 3, 2, 1}) == -1, "reverse order: rho -1");
    // Ties keep number-line order: blocks {7, 7, 3} rank as positions 1, 2, 0. d = (0-1, 1-2, 2-0) -> sum d^2 = 6.
    require(near(orders::spearman({7, 7, 3}), 1 - 6.0 * 6 / (3 * 8), 1e-12), "ties broken by number-line order, as the page does");
    require(std::isnan(orders::spearman({1, 2})), "fewer than 3 reports: no correlation");
    require(orders::decimalLess("999", "1000") && !orders::decimalLess("1000", "999") && orders::decimalLess("1001", "1002"), "exact decimal order");
    std::vector<double> inOrder;
    for (int i = 0; i < 300; ++i) inOrder.push_back(10 + i / 3);  // three reports per block, in number-line order
    const auto strong = orders::test(inOrder, 999, 1);
    require(strong.sigmas > 3 && strong.atFloor, "revealed in number-line order: far from chance");
    Rng rng(9);
    std::vector<double> random;
    for (int i = 0; i < 300; ++i) random.push_back(double(10 + rng.below(100)));
    const auto quiet = orders::test(random, 999, 2);
    require(std::abs(quiet.sigmas) < 3, "blocks at random: within chance, sigmas " + std::to_string(quiet.sigmas));
    require(std::isnan(orders::test({1, 2}).sigmas), "too few reports: no sigma");
}
}  // namespace

int main()
{
    try {
        normalScale();
        noSigmaWithoutWorlds();
        reproducible();
        calibrated();
        findsSignal();
        manyLooks();
        chainOrder();
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << "\n";
        return 1;
    }
    std::cout << "null models: all checks passed\n";
    return 0;
}
