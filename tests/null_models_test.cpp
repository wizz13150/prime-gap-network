// Number Lens null models: reproducible, calibrated, able to find a real signal, honest about many looks.
#include "science/null_models.h"
#include "science/order_nulls.h"
#include "science/table_nulls.h"
#include "science/lag_nulls.h"
#include "science/span_nulls.h"
#include "science/delay_nulls.h"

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
    require(sigmasFromP(1e-100) > 21 && sigmasFromP(1e-100) < 22 && near(std::log10(pFromSigmas(sigmasFromP(1e-100))), -100, 0.01) && std::isfinite(sigmasFromP(0)), "tiny p-values keep a finite sigma (1 - p/2 rounds to 1)");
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

// Distribution matrix: chi-square, fixed margins, a planted cell found after correcting for 64 looks.
void tableChecks()
{
    using tables::Grid;
    require(near(tables::chiSquare(Grid{{10, 0}, {0, 10}}), 20, 1e-12), "chi-square of a perfect 2 x 2 diagonal is N");
    require(near(tables::chiSquare(Grid{{5, 5}, {5, 5}}), 0, 1e-12), "even table: chi-square 0");
    require(!tables::valid(Grid{}) && !tables::valid(Grid{{1, 2}, {3}}) && !tables::valid(Grid{{0, 0}}) && !tables::valid(Grid{{-1, 2}}),
            "empty, ragged, all-zero and negative tables are refused");
    require(tables::test(Grid{{1, 2}, {3}}).cells.empty(), "no answer for a refused table");
    // Hypergeometric: 10 reports, 5 in the row, 5 in the column, all 5 in the cell: P = 1/252, two-sided 2/252.
    require(near(tables::hypergeometricTwoSided(10, 5, 5, 5), 2.0 / 252, 1e-12), "exact cell p-value");
    require(near(tables::hypergeometricTwoSided(10, 5, 5, 2), 1.0, 1e-12) || tables::hypergeometricTwoSided(10, 5, 5, 2) > 0.9, "a typical count is ordinary");
    require(std::isnan(tables::hypergeometricTwoSided(10, 0, 5, 0)), "an empty row says nothing");
    // Independent: every cell drawn from the same law.
    Rng rng(21);
    Grid even(8, std::vector<std::int64_t>(8, 0));
    for (int i = 0; i < 1500; ++i) ++even[rng.below(8)][rng.below(8)];
    const auto quiet = tables::test(even, 499, 5);
    require(std::abs(quiet.overall.sigmas) < 3, "independent table within chance, sigmas " + std::to_string(quiet.overall.sigmas));
    int loud = 0;
    for (const auto& look : quiet.corrected) if (look.zone != nulls::Zone::Ordinary && look.zone != nulls::Zone::None) ++loud;
    require(loud == 0, "no cell beyond chance after correction in an independent table");
    // One planted cell: 60 extra reports in band 2, block range 5.
    Grid planted = even;
    planted[2][5] += 60;
    const auto found = tables::test(planted, 999, 6);
    require(found.overall.sigmas > 3, "planted cell moves the whole table beyond chance");
    require(found.corrected[2 * 8 + 5].adjustedSigmas > 2 && found.corrected[2 * 8 + 5].zone != nulls::Zone::Ordinary,
            "planted cell stays beyond chance after 64 looks");
    // Same margins in every world, so the random tables always add up the same.
    require(found.cells.size() == 64 && found.corrected.size() == 64, "one verdict per cell");
    const auto again = tables::test(planted, 999, 6);
    require(again.overall.p == found.overall.p && again.cells[3].mean == found.cells[3].mean, "same seed, same tables");
}

// Recurrence fingerprint: the page's shares, a planted period found, random placements quiet.
void lagChecks()
{
    // 1 0 1 0 1 0: at k = 2 every revealed ticket with a partner two places on is followed by one -> 1.
    const auto s = lags::shares({1, 0, 1, 0, 1, 0});
    require(s.size() == 5 && near(s[0], 0, 1e-12) && near(s[1], 1, 1e-12), "shares as the page computes them");
    require(lags::test({1, 1, 1}).lags.empty() && lags::test({1, 0}).lags.empty(), "nothing to compare: no answer");
    // Every 16th position revealed, plus a little noise: k = 16 must stand out after 32 looks.
    Rng rng(31);
    std::vector<std::uint8_t> periodic(1024, 0);
    for (std::size_t i = 0; i < periodic.size(); ++i) periodic[i] = (i % 16 == 3) || rng.below(40) == 0;
    const auto found = lags::test(periodic, 499, 8);
    require(found.lags.size() == 32, "32 distances");
    require(found.lags[15].corrected.adjustedSigmas > 3, "planted period 16 found after 32 looks: " + std::to_string(found.lags[15].corrected.adjustedSigmas));
    std::vector<std::uint8_t> random(1024, 0);
    for (auto& v : random) v = rng.below(8) == 0;
    const auto quiet = lags::test(random, 499, 9);
    int loud = 0;
    for (const auto& lag : quiet.lags) if (lag.corrected.zone != nulls::Zone::Ordinary && lag.corrected.zone != nulls::Zone::None) ++loud;
    require(loud == 0, "random placement: no distance beyond chance after correction");
}

// Disclosure span: breaks counted as the page counts them; clustered work stands out, random work does not.
void spanChecks()
{
    const auto b = spans::breaks({0, 1, 2, 5, 6, 20});
    require(b.count == 2 && b.largest == 13, "breaks between covered positions");
    require(spans::test(2, 2, 0, 0).worlds == 0 && spans::test(100, 1, 0, 0).worlds == 0, "nothing to compare: no answer");
    // 200 positions covered in two blocks at both ends of a 10,000 span: one huge break, far beyond chance.
    const auto clustered = spans::test(10000, 200, 9800, 1, 499, 4);
    require(clustered.worlds == 499 && clustered.largest.sigmas > 2.5 && clustered.count.sigmas < -2.5,
            "two blocks: largest break above, number of breaks below chance");
    // The same amount placed at random: an ordinary span.
    Rng rng(77);
    std::vector<std::int64_t> picked{0, 9999};
    for (int i = 0; i < 198; ++i) picked.push_back(1 + std::int64_t(rng.below(9998)));
    std::sort(picked.begin(), picked.end());
    picked.erase(std::unique(picked.begin(), picked.end()), picked.end());
    const auto real = spans::breaks(picked);
    const auto quiet = spans::test(10000, std::int64_t(picked.size()), real.largest, real.count, 499, 5);
    require(std::abs(quiet.largest.sigmas) < 3 && std::abs(quiet.count.sigmas) < 3, "random work: an ordinary span");
    require(spans::worldsFor(200000) >= nulls::MinWorlds + 80 && spans::worldsFor(1000) == nulls::DefaultWorlds, "worlds follow the work budget");
}

// Disclosure delays: one value per block; a slow drift and slow/fast periods found, steady delays quiet.
void delayChecks()
{
    const auto b = delays::byBlock({{10, 0}, {10, 2}, {12, 1}});
    require(b.heights.size() == 2 && near(b.means[0], std::log(3.0) / 2, 1e-12) && near(b.means[1], std::log(2.0), 1e-12),
            "one mean of log(1 + delay) per registration block");
    require(delays::test({{1, 1}, {2, 1}, {3, 1}}).blocks == 3 && !std::isfinite(delays::test({{1, 1}, {2, 1}, {3, 1}}).drift.p), "too few blocks: no answer");
    Rng rng(5);
    std::vector<std::pair<std::int64_t, std::int64_t>> slower, steady, periods;
    for (std::int64_t h = 0; h < 300; ++h)
        for (int r = 0; r < 3; ++r) {
            slower.emplace_back(h, std::int64_t(h / 30 + rng.below(4)));
            steady.emplace_back(h, std::int64_t(rng.below(12)));
            periods.emplace_back(h, std::int64_t(((h / 25) % 2 ? 8 : 1) + rng.below(3)));
        }
    const auto s = delays::test(slower, 499, 3);
    require(s.blocks == 300 && s.driftLook.adjustedSigmas > 2.5, "audits that get slower: drift found");
    const auto q = delays::test(steady, 499, 3);
    require(std::abs(q.driftLook.adjustedSigmas) < 3 && std::abs(q.clusteringLook.adjustedSigmas) < 3, "steady delays: nothing beyond chance");
    const auto p = delays::test(periods, 499, 3);
    require(p.clusteringLook.adjustedSigmas > 2.5, "slow and fast periods: clustering found");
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
        tableChecks();
        lagChecks();
        spanChecks();
        delayChecks();
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << "\n";
        return 1;
    }
    std::cout << "null models: all checks passed\n";
    return 0;
}
