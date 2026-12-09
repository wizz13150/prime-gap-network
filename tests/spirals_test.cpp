// Number Lens, Ulam & Sacks spirals (science/spirals.h): positions against a table written by hand, Euler's diagonal,
// and the richest diagonal of real primes against random odd integers of the same density.
#include "science/spirals.h"
#include "science/spirals_json.h"

#include <QFile>
#include <QJsonDocument>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace pgn::science;
namespace sv = pgn::science::spirals;

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL spirals: %s (after %d checks)\n", why, checks);
        std::exit(1);
    }
}
}  // namespace

int main(int argc, char** argv)
{
    // Ulam, by hand:   17 16 15 14 13
    //                  18  5  4  3 12
    //                  19  6  1  2 11
    //                  20  7  8  9 10
    //                  21 22 23 24 25   (then 26 to the right of 25)
    const long long table[][3] = {{1, 0, 0},  {2, 1, 0},   {3, 1, 1},   {4, 0, 1},   {5, -1, 1},  {6, -1, 0},  {7, -1, -1},
                                  {8, 0, -1}, {9, 1, -1},  {10, 2, -1}, {11, 2, 0},  {12, 2, 1},  {13, 2, 2},  {14, 1, 2},
                                  {15, 0, 2}, {16, -1, 2}, {17, -2, 2}, {18, -2, 1}, {19, -2, 0}, {20, -2, -1}, {21, -2, -2},
                                  {22, -1, -2}, {23, 0, -2}, {24, 1, -2}, {25, 2, -2}, {26, 3, -2}, {49, 3, -3}, {50, 4, -3}};
    for (const auto& row : table) {
        const auto p = sv::ulam(std::uint64_t(row[0]));
        need(p.x == row[1] && p.y == row[2], "Ulam position from the hand-written table");
    }
    // Every cell of a 101 x 101 spiral exactly once.
    std::map<std::pair<long long, long long>, int> seen;
    bool inside = true;
    for (std::uint64_t n = 1; n <= 101 * 101; ++n) {
        const auto p = sv::ulam(n);
        ++seen[{p.x, p.y}];
        inside = inside && std::abs(p.x) <= 50 && std::abs(p.y) <= 50;
    }
    need(inside && seen.size() == 101 * 101, "each cell of the square once");
    // Sacks: squares on the positive x axis, radius sqrt(n).
    for (std::uint64_t k = 1; k <= 6; ++k) {
        const auto [x, y] = sv::sacks(k * k);
        need(std::abs(x - double(k)) < 1e-9 && std::abs(y) < 1e-9, "Sacks: k squared at (k, 0)");
    }
    const auto [x2, y2] = sv::sacks(2);
    need(std::abs(std::hypot(x2, y2) - std::sqrt(2.0)) < 1e-12 && x2 < 0 && y2 > 0, "Sacks: 2 at radius sqrt 2, 0.414 of a turn (up and left)");

    // Euler: centred on 41, the rising diagonal through the centre holds 41, 43, 47, 53, 61, 71, ...: n^2 + n + 41.
    const auto e = sv::analyse(41, 81, 49);
    need(e.error.isEmpty(), "Euler's spiral");
    const sv::Line* euler = nullptr;
    for (const auto& line : e.richest)
        if (line.orientation == 0 && line.offset == 0) euler = &line;
    need(euler != nullptr, "Euler's diagonal is among the richest");
    std::vector<std::uint64_t> want;
    for (std::uint64_t k = 0; k < 8; ++k) want.push_back(k * k + k + 41);
    // The line also holds the other half-diagonal; its smallest numbers interleave, so check membership.
    for (std::uint64_t k = 0; k < 6; ++k) {
        const auto p = sv::ulam(k * k + k + 41 - 41 + 1);
        need(p.x == p.y, "k^2 + k + 41 sits on the diagonal x = y");
    }
    std::printf("centre 41: richest ratio %.2f (worlds best %.2f..%.2f), %d primes on Euler's line of %d odd\n", e.best, e.c.low, e.c.high,
                euler->primes, euler->odd);
    need(e.c.atFloor && e.best > 2, "Euler's diagonal is far beyond random odd integers");

    // Centre 1 and centre 1 000 001: the richest diagonal still beats chance.
    const auto one = sv::analyse(1, 201, 99);
    std::printf("centre 1: %zu primes, richest %.2f (worlds %.2f..%.2f) %+.1f sigma, gaps of %d+: %zu\n", one.primes.size(), one.best, one.c.low,
                one.c.high, one.c.sigmas, one.minGap, one.gapStarts.size());
    need(one.primes.size() == sieve::primesUpTo(40401).size(), "every prime of the spiral, as the plain sieve counts them");
    need(one.c.atFloor, "the richest diagonal beats every random world");
    need(one.randomWorld.size() > 3500 && one.randomWorld.size() < 5000, "a random world of about the same size");
    need(std::all_of(one.randomWorld.begin(), one.randomWorld.end(), [](std::uint64_t n) { return n % 2 == 1; }), "random worlds draw odd numbers only");
    const auto far = sv::analyse(1000001, 201, 49);
    std::printf("centre 1e6+1: richest %.2f (worlds %.2f..%.2f)\n", far.best, far.c.low, far.c.high);
    need(far.error.isEmpty() && far.best > far.c.mean, "far from the origin too");

    // The packet.
    const auto packet = spiralsFor("41", 19);
    if (argc == 3 && std::string(argv[1]) == "--json") {
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(spiralsFor("41")).toJson(QJsonDocument::Compact));
    }
    need(packet.value("status") == "ready" && packet.value("schema") == "PGN_NUMBER_LENS_SPIRALS_V1", "packet");
    const auto firstPrime = packet.value("primes").toArray().first().toArray();
    need(firstPrime.at(0).toDouble() == 41 && firstPrime.at(1).toDouble() == 0 && firstPrime.at(2).toDouble() == 0, "41 at the centre");
    need(spiralsFor("7").value("status") == "unavailable", "only the offered centres");

    std::printf("PASS spirals: %d checks\n", checks);
    return 0;
}
