// Number Lens, Map of tickets and Persistence diagram (science/shapes.h): two separate clusters, a noisy circle with
// its loop, the same map for the same seed, Cramér tickets against Rényi's representation, and the exact sieve.
#include "science/shapes.h"
#include "science/shapes_json.h"

#include <QFile>
#include <QJsonDocument>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace pgn::science;
namespace sh = pgn::science::shapes;

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL shapes: %s (after %d checks)\n", why, checks);
        std::exit(1);
    }
}
double normal(pgn::science::extremes::Rng& rng)
{
    return std::sqrt(-2 * std::log(rng.uniform())) * std::cos(2 * std::numbers::pi * rng.uniform());
}
}  // namespace

int main(int argc, char** argv)
{
    pgn::science::extremes::Rng rng(7);
    // Two clusters of 60 points in 10 dimensions, 8 apart.
    sh::Cloud two;
    for (int i = 0; i < 120; ++i) {
        std::vector<double> row;
        for (int k = 0; k < 10; ++k) row.push_back(normal(rng) + (i < 60 && k == 0 ? 8 : 0));
        two.push_back(row);
    }
    const auto map = sh::umap(two, 11);
    int same = 0;
    for (std::size_t i = 0; i < map.size(); ++i) {
        std::size_t best = i == 0 ? 1 : 0;
        for (std::size_t j = 0; j < map.size(); ++j) {
            if (j == i) continue;
            const auto d = [&](std::size_t a) { return std::hypot(map[i][0] - map[a][0], map[i][1] - map[a][1]); };
            if (d(j) < d(best)) best = j;
        }
        same += (i < 60) == (best < 60);
    }
    std::printf("two clusters: %d of 120 points have their nearest map neighbour in their own cluster\n", same);
    need(same >= 118, "UMAP keeps the two clusters apart");
    // Centres of the two clusters on the map far apart compared with their spread.
    double cx[2] = {0, 0}, cy[2] = {0, 0};
    for (std::size_t i = 0; i < 120; ++i) cx[i >= 60] += map[i][0] / 60, cy[i >= 60] += map[i][1] / 60;
    double spread = 0;
    for (std::size_t i = 0; i < 120; ++i) spread += std::hypot(map[i][0] - cx[i >= 60], map[i][1] - cy[i >= 60]) / 120;
    need(std::hypot(cx[0] - cx[1], cy[0] - cy[1]) > 3 * spread, "the clusters' centres far apart on the map");
    const auto again = sh::umap(two, 11), other = sh::umap(two, 12);
    need(again == map, "same seed, same map");
    need(other != map, "another seed, another layout");
    const auto d2 = sh::density(two);
    const auto pd2 = sh::summarise(sh::persistence(two));
    std::printf("two clusters: clumpiness %.3f, groups %.1f, loops %.2f\n", d2.clumpiness, pd2.groups, pd2.loops);
    // Persistence sees two plain groups: in the plane, 20 apart, spread 1.
    sh::Cloud apart;
    for (int i = 0; i < 80; ++i) apart.push_back({normal(rng) + (i < 40 ? 20 : 0), normal(rng)});
    const auto pa = sh::summarise(sh::persistence(apart));
    std::printf("two groups in the plane: groups %.1f\n", pa.groups);
    need(pa.groups > 20, "persistence: one cluster merges far later than the others");

    // A noisy circle: one loop that lives long.
    sh::Cloud circle;
    for (int i = 0; i < 60; ++i) {
        const double a = 2 * std::numbers::pi * i / 60;
        circle.push_back({std::cos(a) + 0.05 * normal(rng), std::sin(a) + 0.05 * normal(rng)});
    }
    const auto dc = sh::persistence(circle);
    double longest = 0, second = 0;
    for (const auto& v : dc)
        if (v.dim == 1) {
            if (v.life() > longest) second = longest, longest = v.life();
            else second = std::max(second, v.life());
        }
    std::printf("noisy circle: longest loop %.3f, next %.3f\n", longest, second);
    need(longest > 1.0 && second < 0.2, "a noisy circle gives one persistent loop");
    // A filled disc: no long loop.
    sh::Cloud disc;
    while (disc.size() < 60) {
        const double x = rng.uniform() * 2 - 1, y = rng.uniform() * 2 - 1;
        if (x * x + y * y <= 1) disc.push_back({x, y});
    }
    need(sh::summarise(sh::persistence(disc)).loops < sh::summarise(dc).loops / 3, "a filled disc has no lasting loop");
    // Exactness on a square: 4 corners of side 1, one loop born at 1, filled at sqrt 2.
    const auto sq = sh::persistence({{0, 0}, {1, 0}, {1, 1}, {0, 1}});
    int loops = 0, clusters = 0;
    for (const auto& v : sq) {
        if (v.dim == 1) {
            ++loops;
            need(std::abs(v.birth - 1) < 1e-12 && std::abs(v.death - std::sqrt(2.0)) < 1e-12, "the square's loop from 1 to sqrt 2");
        } else {
            ++clusters;
            need(std::abs(v.death - 1) < 1e-12, "the square's corners join at 1");
        }
    }
    need(loops == 1 && clusters == 3, "a square: 3 finite clusters and 1 loop");
    for (const auto& v : sq) {
        need(v.links.size() == (v.dim ? 4u : 1u), "a cluster ends with one link, the square's loop has four");
        std::array<int, 4> ends{};
        for (const auto& [i, j] : v.links) ++ends[i], ++ends[j];
        need(!v.dim || ends == std::array<int, 4>{2, 2, 2, 2}, "the loop is closed: two links at each corner");
    }

    // Cramér tickets: the largest gap of n exponentials has mean H_n (times ln x), up to the even rounding.
    {
        pgn::science::extremes::Rng r2(3);
        const double lnX = 20, width = 2e5, n = width / lnX;
        const auto rows = sh::cramer(4000, {1, 10, 100}, width, lnX, r2);
        double first = 0, tenth = 0, hundredth = 0;
        for (const auto& row : rows) first += row[0] / 4000, tenth += row[1] / 4000, hundredth += row[2] / 4000;
        const auto h = [](double m) { return std::log(m) + 0.5772156649015329 + 1 / (2 * m); };
        std::printf("cramer: rank 1 %.3f (H_n %.3f), rank 10 %.3f (%.3f), rank 100 %.3f (%.3f)\n", first, h(n), tenth, h(n) - h(9), hundredth,
                    h(n) - h(99));
        need(std::abs(first - h(n)) < 0.06 && std::abs(tenth - (h(n) - h(9))) < 0.03 && std::abs(hundredth - (h(n) - h(99))) < 0.02,
             "Rényi's representation gives the expected largest gaps");
        need(std::all_of(rows.begin(), rows.end(), [](const auto& row) { return row[0] >= row[1] && row[1] >= row[2]; }), "largest first");
    }

    // The exact sieve, analysed in full.
    const auto t0 = std::chrono::steady_clock::now();
    const auto tickets = shapesSieveTickets();
    need(tickets.size() == 200, "200 sieve tickets");
    bool full = true;
    for (const auto& t : tickets) full = full && t.gaps.size() == 100 && t.gaps.front() >= t.gaps.back() && int(t.gaps.back()) % 2 == 0;
    need(full, "each with its 100 largest gaps, even, largest first");
    const double lnX = std::log(1e9 + 2e7);
    const auto r = sh::analyse(tickets, lnX, 2e5, 199, 99);
    const auto t1 = std::chrono::steady_clock::now();
    need(r.error.isEmpty(), "sieve analysed");
    std::printf("sieve: %zu tickets, ranks %zu; clumpiness %.3f (worlds %.3f..%.3f) %+.1f; isolation %.2f (%.2f..%.2f) %+.1f; "
                "groups %.2f (%.2f..%.2f) %+.1f; loops %.3f (%.3f..%.3f) %+.1f; %.1f s\n",
                r.real.rows.size(), r.real.ranks.size(), r.clumpiness.c.observed, r.clumpiness.c.low, r.clumpiness.c.high, r.clumpiness.c.sigmas,
                r.isolation.c.observed, r.isolation.c.low, r.isolation.c.high, r.isolation.c.sigmas, r.groups.c.observed, r.groups.c.low,
                r.groups.c.high, r.groups.c.sigmas, r.loops.c.observed, r.loops.c.low, r.loops.c.high, r.loops.c.sigmas,
                std::chrono::duration<double>(t1 - t0).count());
    need(r.map.size() == 400 && r.diagram.size() > 79, "map of 200 + 200, diagram of 80 tickets");
    const auto r2 = sh::analyse(tickets, lnX, 2e5, 19, 19);
    need(r2.map == r.map, "the same tickets, the same map");

    const auto packet = shapesPacket("sieve", tickets, lnX, 2e5, {}, {}, 19, 19);
    need(packet.value("status") == "ready" && packet.value("schema") == "PGN_NUMBER_LENS_SHAPES_V1", "packet");
    need(packet.value("points").toArray().size() == 400, "every point sent");
    need(packet.value("shape_points").toArray().size() == 80, "the ranges of the diagram sent");
    for (const auto& row : packet.value("diagram").toArray()) {
        const auto links = row.toArray().at(3).toArray();
        need(links.size() >= 2 && links.size() % 2 == 0, "every feature names its ranges");
        for (const auto& link : links) need(link.toInt(-1) >= 0 && link.toInt() < 80, "a range of the diagram");
    }
    for (const auto& p : packet.value("shape_points").toArray()) need(p.toObject().contains("start") && !p.toObject().contains("lower"), "a sieve names a range by its first integer");
    // A range of the chain is named by a prime it holds, never by the block that published it.
    std::vector<QString> lowers;
    for (std::size_t i = 0; i < tickets.size(); ++i) lowers.push_back(QString("prime-%1").arg(i));
    const auto chain = shapesPacket("chain", tickets, lnX, 2e5, {}, {}, 19, 19, lowers);
    QSet<QString> named;
    for (const auto& p : chain.value("points").toArray())
        if (p.toObject().value("kind") == "real") need(!p.toObject().contains("start"), "one name only"), named.insert(p.toObject().value("lower").toString());
    need(named.size() == 200 && !named.contains(QString()), "each range has a name of its own");
    if (argc == 3 && std::string(argv[1]) == "--json") {
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(shapesSievePacket()).toJson(QJsonDocument::Compact));
    }
    ExtremeInput none;
    none.error = "nothing";
    need(shapesFor("chain", none).value("status") == "unavailable", "no input, no picture");
    std::vector<pgn::science::extremes::Ticket> thin(20);
    for (auto& t : thin) t.gaps = {30, 20};
    need(shapesPacket("own", thin, 20, 1e5, {}).value("status") == "too_few", "two gaps per ticket: too few for a profile");
    // Ranges that all list the same gaps have no typical distance: said in words, never read past an empty list.
    std::vector<pgn::science::extremes::Ticket> alike(20);
    for (auto& t : alike) t.gaps = {300, 280, 260, 250, 240};
    need(shapesPacket("own", alike, 20, 1e5, {}).value("error").toString().contains("same gaps"), "the same gaps everywhere");

    std::printf("PASS shapes: %d checks\n", checks);
    return 0;
}
