#pragma once
// Shapes (study of 9 Dec 2026, step 12): a map of tickets (UMAP) and a persistence diagram (topological data analysis).
//
// Each ticket becomes a profile: its largest gaps at fixed ranks (1st, 2nd, 3rd, 5th, 10th, ...), in units of ln x.
// - Map of tickets: UMAP (McInnes, Healy & Melville, 2018) written out here: fuzzy k-nearest-neighbour graph, then a
//   layout by stochastic gradient descent, random start from a fixed seed (the original starts from a spectral layout;
//   a fixed seed gives the same map every time).
// - Persistence diagram: the Vietoris-Rips filtration of the profiles, H0 (clusters) and H1 (loops), by the standard
//   column reduction over Z/2, up to the enclosing radius, beyond which the complex is a cone and nothing more happens.
//
// Null model: Cramér tickets of the same width and height. A ticket of n gaps drawn as independent exponentials of
// mean ln x has its largest gaps given exactly by Rényi's representation, X(k) = sum_{j >= k} E_j / j (the tail beyond
// the 100th as a normal of the same mean and variance), rounded to even lengths as real gaps are. Every statistic is
// scale-free (a ratio of distances in the same cloud), so the verdicts ask about shape, not about level: whether real
// largest gaps are shorter than Cramér's is Extremes per ticket's question.

#include "science/gap_extremes.h"
#include "science/null_models.h"

#include <QString>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <numeric>
#include <vector>

namespace pgn::science::shapes {

using Cloud = std::vector<std::vector<double>>;
using Plane = std::vector<std::array<double, 2>>;

inline constexpr int Neighbours = 15;
inline constexpr int Epochs = 300;
inline constexpr double CurveA = 1.577, CurveB = 0.8951;  // UMAP's curve for min_dist 0.1, spread 1
inline constexpr int MaxMapTickets = 1024, MaxShapeTickets = 80;
inline constexpr int DensityNeighbour = 5;  // the k of "distance to the k-th nearest neighbour"
inline constexpr std::array<int, 10> Ranks = {1, 2, 3, 5, 10, 20, 30, 50, 70, 100};
inline constexpr std::uint64_t DefaultSeed = 20261209;

// Each column to mean 0 and spread 1 (a constant column becomes 0).
inline Cloud standardised(Cloud c)
{
    if (c.empty()) return c;
    const std::size_t d = c.front().size();
    for (std::size_t k = 0; k < d; ++k) {
        double mean = 0, square = 0;
        for (const auto& row : c) mean += row[k];
        mean /= double(c.size());
        for (const auto& row : c) square += (row[k] - mean) * (row[k] - mean);
        const double sd = std::sqrt(square / double(c.size()));
        for (auto& row : c) row[k] = sd > 0 ? (row[k] - mean) / sd : 0;
    }
    return c;
}

inline std::vector<double> distances(const Cloud& c)
{
    const std::size_t n = c.size();
    auto d = std::vector<double>(n * n, 0.0);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j) {
            double s = 0;
            for (std::size_t k = 0; k < c[i].size(); ++k) s += (c[i][k] - c[j][k]) * (c[i][k] - c[j][k]);
            d[i * n + j] = d[j * n + i] = std::sqrt(s);
        }
    return d;
}

// The distance of each point to its k-th nearest neighbour.
inline std::vector<double> kthNeighbour(const std::vector<double>& d, std::size_t n, int k)
{
    auto out = std::vector<double>(n, 0.0);
    std::vector<double> row;
    for (std::size_t i = 0; i < n; ++i) {
        row.clear();
        for (std::size_t j = 0; j < n; ++j)
            if (j != i) row.push_back(d[i * n + j]);
        const std::size_t at = std::min<std::size_t>(std::size_t(std::max(1, k)) - 1, row.size() - 1);
        std::nth_element(row.begin(), row.begin() + std::ptrdiff_t(at), row.end());
        out[i] = row[at];
    }
    return out;
}

inline double median(std::vector<double> v)
{
    if (v.empty()) return std::nan("");
    const std::size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(m), v.end());
    return v[m];
}

// Clumpiness: mean distance to the 5th neighbour over the median distance between any two points. Small when the
// points gather in groups, larger for one even cloud. Isolation: each point's distance to its 5th neighbour over the
// median of those; the largest is the most isolated point.
struct Density {
    double clumpiness = std::nan(""), isolation = std::nan("");
    std::vector<double> scores;
};
inline Density density(const Cloud& c)
{
    Density out;
    const std::size_t n = c.size();
    if (n < std::size_t(DensityNeighbour) + 2) return out;
    const auto d = distances(c);
    const auto kth = kthNeighbour(d, n, DensityNeighbour);
    std::vector<double> pairs;
    pairs.reserve(n * (n - 1) / 2);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j) pairs.push_back(d[i * n + j]);
    const double all = median(pairs), typical = median(kth);
    if (!(all > 0) || !(typical > 0)) return out;
    out.clumpiness = std::accumulate(kth.begin(), kth.end(), 0.0) / double(n) / all;
    for (const double v : kth) out.scores.push_back(v / typical);
    out.isolation = *std::max_element(out.scores.begin(), out.scores.end());
    return out;
}

// UMAP layout of a cloud in the plane. Same cloud, same seed: the same map, bit for bit.
inline Plane umap(const Cloud& cloud, std::uint64_t seed = DefaultSeed, int neighbours = Neighbours, int epochs = Epochs)
{
    const std::size_t n = cloud.size();
    Plane y(n, {0.0, 0.0});
    if (n < 3) return y;
    const int k = std::min<int>(neighbours, int(n) - 1);
    const auto d = distances(cloud);
    // Fuzzy membership of each point's k nearest neighbours.
    auto p = std::vector<double>(n * n, 0.0);
    double meanDistance = 0;
    for (const double v : d) meanDistance += v;
    meanDistance /= double(n * (n - 1));
    std::vector<std::size_t> order(n);
    for (std::size_t i = 0; i < n; ++i) {
        std::iota(order.begin(), order.end(), std::size_t(0));
        std::swap(order[i], order[n - 1]);
        std::partial_sort(order.begin(), order.begin() + k, order.end() - 1,
                          [&](std::size_t a, std::size_t b) { return d[i * n + a] < d[i * n + b] || (d[i * n + a] == d[i * n + b] && a < b); });
        double rho = 0;
        for (int m = 0; m < k; ++m)
            if (d[i * n + order[std::size_t(m)]] > 0) {
                rho = d[i * n + order[std::size_t(m)]];
                break;
            }
        const double target = std::log2(double(k));
        double lo = 0, hi = INFINITY, sigma = 1;
        for (int step = 0; step < 64; ++step) {
            double sum = 0;
            for (int m = 0; m < k; ++m) sum += std::exp(-std::max(0.0, d[i * n + order[std::size_t(m)]] - rho) / sigma);
            if (std::abs(sum - target) < 1e-5) break;
            if (sum > target) {
                hi = sigma;
                sigma = (lo + hi) / 2;
            } else {
                lo = sigma;
                sigma = std::isinf(hi) ? sigma * 2 : (lo + hi) / 2;
            }
        }
        sigma = std::max(sigma, 1e-3 * meanDistance);
        for (int m = 0; m < k; ++m) {
            const std::size_t j = order[std::size_t(m)];
            p[i * n + j] = std::exp(-std::max(0.0, d[i * n + j] - rho) / sigma);
        }
    }
    struct Edge {
        std::size_t i, j;
        double every, next;
    };
    std::vector<Edge> edges;
    double top = 0;
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j) {
            const double a = p[i * n + j], b = p[j * n + i], w = a + b - a * b;
            if (w > 0) {
                edges.push_back({i, j, w, 0});
                top = std::max(top, w);
            }
        }
    std::erase_if(edges, [&](const Edge& e) { return e.every < top / epochs; });
    for (auto& e : edges) e.every = e.next = top / e.every;
    extremes::Rng rng(seed);
    for (auto& point : y) point = {rng.uniform() * 20 - 10, rng.uniform() * 20 - 10};
    const auto clip = [](double v) { return std::clamp(v, -4.0, 4.0); };
    for (int epoch = 1; epoch <= epochs && !extremes::stopping; ++epoch) {
        const double alpha = 1.0 - double(epoch - 1) / epochs;
        for (auto& e : edges) {
            if (e.next > epoch) continue;
            e.next += e.every;
            for (int side = 0; side < 2; ++side) {
                const std::size_t a = side ? e.j : e.i, b = side ? e.i : e.j;
                double dx = y[a][0] - y[b][0], dy = y[a][1] - y[b][1], d2 = dx * dx + dy * dy;
                if (d2 > 0) {
                    const double c = -2 * CurveA * CurveB * std::pow(d2, CurveB - 1) / (CurveA * std::pow(d2, CurveB) + 1);
                    const double gx = clip(c * dx) * alpha, gy = clip(c * dy) * alpha;
                    y[a][0] += gx, y[a][1] += gy;
                    y[b][0] -= gx, y[b][1] -= gy;
                }
                for (int neg = 0; neg < 5; ++neg) {
                    const std::size_t c = rng.below(n);
                    if (c == a) continue;
                    dx = y[a][0] - y[c][0], dy = y[a][1] - y[c][1], d2 = dx * dx + dy * dy;
                    if (d2 > 0) {
                        const double g = 2 * CurveB / ((0.001 + d2) * (CurveA * std::pow(d2, CurveB) + 1));
                        y[a][0] += clip(g * dx) * alpha, y[a][1] += clip(g * dy) * alpha;
                    }
                }
            }
        }
    }
    return y;
}

// Persistence of a Vietoris-Rips filtration: dimension 0 (a cluster merging into another) and dimension 1 (a loop
// filled in). The one cluster that never dies is left out.
struct Interval {
    int dim = 0;
    double birth = 0, death = 0;
    std::vector<std::array<std::uint32_t, 2>> links;  // the link that joins two clusters, or the links around the loop
    double life() const { return death - birth; }
};
inline std::vector<Interval> persistence(const Cloud& cloud)
{
    std::vector<Interval> out;
    const std::size_t n = cloud.size();
    if (n < 3) return out;
    const auto d = distances(cloud);
    double enclosing = INFINITY;
    for (std::size_t i = 0; i < n; ++i) enclosing = std::min(enclosing, *std::max_element(d.begin() + std::ptrdiff_t(i * n), d.begin() + std::ptrdiff_t((i + 1) * n)));
    struct Edge {
        double length;
        std::uint32_t i, j;
    };
    std::vector<Edge> edges;
    for (std::uint32_t i = 0; i < n; ++i)
        for (std::uint32_t j = i + 1; j < n; ++j)
            if (d[i * n + j] <= enclosing) edges.push_back({d[i * n + j], i, j});
    std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) {
        return a.length < b.length || (a.length == b.length && (a.i < b.i || (a.i == b.i && a.j < b.j)));
    });
    auto rank = std::vector<int>(n * n, -1);
    for (std::size_t e = 0; e < edges.size(); ++e) rank[edges[e].i * n + edges[e].j] = rank[edges[e].j * n + edges[e].i] = int(e);
    // H0: Kruskal.
    std::vector<std::uint32_t> parent(n);
    std::iota(parent.begin(), parent.end(), 0u);
    const auto root = [&](std::uint32_t v) {
        while (parent[v] != v) v = parent[v] = parent[parent[v]];
        return v;
    };
    for (const auto& e : edges) {
        const auto a = root(e.i), b = root(e.j);
        if (a == b) continue;
        parent[std::max(a, b)] = std::min(a, b);
        out.push_back({0, 0, e.length, {{e.i, e.j}}});
    }
    // H1: reduce the boundary columns of the triangles, in filtration order.
    struct Triangle {
        std::array<int, 3> edges;  // ranks, largest first
    };
    std::vector<Triangle> triangles;
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j) {
            const int ij = rank[i * n + j];
            if (ij < 0) continue;
            for (std::size_t k = j + 1; k < n; ++k) {
                const int ik = rank[i * n + k], jk = rank[j * n + k];
                if (ik < 0 || jk < 0) continue;
                std::array<int, 3> t = {ij, ik, jk};
                std::sort(t.begin(), t.end(), std::greater<int>());
                triangles.push_back({t});
            }
        }
    std::sort(triangles.begin(), triangles.end(), [](const Triangle& a, const Triangle& b) { return a.edges < b.edges; });
    auto owner = std::vector<int>(edges.size(), -1);
    std::vector<std::vector<int>> kept;  // reduced columns that own a pivot, largest rank first
    std::vector<int> column, merged;
    for (const auto& t : triangles) {
        if (owner[std::size_t(t.edges[0])] < 0) {  // an apparent pair: nothing to add
            owner[std::size_t(t.edges[0])] = int(kept.size());
            kept.push_back({t.edges.begin(), t.edges.end()});
        } else {
            column.assign(t.edges.begin(), t.edges.end());
            while (!column.empty() && owner[std::size_t(column.front())] >= 0) {
                const auto& other = kept[std::size_t(owner[std::size_t(column.front())])];
                merged.clear();
                std::set_symmetric_difference(column.begin(), column.end(), other.begin(), other.end(), std::back_inserter(merged), std::greater<int>());
                column.swap(merged);
            }
            if (column.empty()) continue;
            owner[std::size_t(column.front())] = int(kept.size());
            kept.push_back(column);
        }
        const double birth = edges[std::size_t(kept.back().front())].length, death = edges[std::size_t(t.edges[0])].length;
        if (death > birth) {
            out.push_back({1, birth, death, {}});
            for (const int e : kept.back()) out.back().links.push_back({edges[std::size_t(e)].i, edges[std::size_t(e)].j});
        }
    }
    return out;
}

// Two scale-free numbers from a diagram, both over the median death of the clusters (the typical neighbour distance):
// the longest cluster life (well-separated groups) and the longest loop life (a hole that survives).
struct Summary {
    double groups = std::nan(""), loops = 0;
};
inline Summary summarise(const std::vector<Interval>& diagram)
{
    Summary s;
    std::vector<double> deaths;
    double loop = 0;
    for (const auto& v : diagram) {
        if (v.dim == 0) deaths.push_back(v.death);
        else loop = std::max(loop, v.life());
    }
    const double typical = median(deaths);
    if (!(typical > 0)) return s;
    s.groups = *std::max_element(deaths.begin(), deaths.end()) / typical;
    s.loops = loop / typical;
    return s;
}

// A ticket's profile: its largest gaps at the chosen ranks, over ln x.
struct Profiles {
    Cloud rows;
    std::vector<int> ranks;
    std::vector<std::size_t> tickets;  // the index in the input of each row
    int dropped = 0;                   // tickets with fewer listed gaps than the last rank
};
inline Profiles profiles(const std::vector<extremes::Ticket>& tickets, double lnX)
{
    Profiles out;
    if (tickets.empty() || !(lnX > 0)) return out;
    // The most ranks that at least three tickets in four can fill.
    std::vector<std::size_t> sizes;
    for (const auto& t : tickets) sizes.push_back(t.gaps.size());
    std::sort(sizes.begin(), sizes.end());
    const std::size_t usual = sizes[sizes.size() / 4];
    for (const int r : Ranks)
        if (std::size_t(r) <= usual) out.ranks.push_back(r);
    if (out.ranks.size() < 3) {
        out.ranks.clear();
        return out;
    }
    for (std::size_t i = 0; i < tickets.size(); ++i) {
        const auto& g = tickets[i].gaps;
        if (g.size() < std::size_t(out.ranks.back())) {
            ++out.dropped;
            continue;
        }
        std::vector<double> row;
        for (const int r : out.ranks) row.push_back(g[std::size_t(r - 1)] / lnX);
        out.rows.push_back(std::move(row));
        out.tickets.push_back(i);
    }
    return out;
}

// Cramér tickets: the largest gaps of n independent exponentials of mean ln x, exactly through Rényi's representation
// up to the 100th, the rest of the sum as a normal of the same mean and variance; rounded to even lengths.
inline Cloud cramer(std::size_t count, const std::vector<int>& ranks, double width, double lnX, extremes::Rng& rng)
{
    Cloud out;
    const double n = std::max(200.0, width / lnX);
    const int top = Ranks.back();
    double tailMean = 0, tailVariance = 0;
    // sum_{j = top+1}^{n} 1/j and 1/j^2, by the usual expansions.
    const auto harmonic = [](double m) { return std::log(m) + 0.5772156649015329 + 1 / (2 * m) - 1 / (12 * m * m); };
    tailMean = harmonic(n) - harmonic(top);
    tailVariance = (1.0 / top - 1.0 / n) - (1 / (2.0 * top * top) - 1 / (2 * n * n));
    for (std::size_t t = 0; t < count; ++t) {
        double u1 = rng.uniform(), u2 = rng.uniform();
        const double normal = std::sqrt(-2 * std::log(u1)) * std::cos(2 * std::numbers::pi * u2);
        double sum = tailMean + std::sqrt(std::max(0.0, tailVariance)) * normal;
        std::array<double, 101> at{};
        for (int j = top; j >= 1; --j) {
            sum += rng.exponential() / j;
            at[std::size_t(j)] = sum;
        }
        std::vector<double> row;
        for (const int r : ranks) row.push_back(std::max(2.0, 2 * std::round(at[std::size_t(r)] * lnX / 2)) / lnX);
        out.push_back(std::move(row));
    }
    return out;
}

// Evenly spaced picks when there are more than `limit`, so the map and the diagram stay bounded.
inline std::vector<std::size_t> evenly(std::size_t n, std::size_t limit)
{
    std::vector<std::size_t> out;
    if (n <= limit) {
        for (std::size_t i = 0; i < n; ++i) out.push_back(i);
        return out;
    }
    for (std::size_t i = 0; i < limit; ++i) out.push_back(i * n / limit);
    return out;
}

struct Verdict {
    nulls::Comparison c;
    double adjustedSigmas = std::nan("");
    const char* adjustedZone = "";
};
struct Result {
    Profiles real;
    std::vector<std::size_t> mapped;  // rows of `real` on the map (all, or evenly spaced 1,024)
    Cloud world;                      // one Cramér world of the same size, drawn on the map with them
    Plane map;                        // the real rows first, then the world's
    Density realDensity;
    std::vector<std::size_t> shaped;  // rows of `real` in the diagram (evenly spaced 80)
    Plane shapedMap;                  // the same rows in the plane, to draw their links and loops
    std::vector<Interval> diagram, worldDiagram;
    std::vector<double> worldLoops, worldGroups;
    Verdict clumpiness, isolation, groups, loops;
    double isolatedAbove = std::nan("");  // the worlds' 95 % of their most isolated point
    int worlds = 0, shapeWorlds = 0;
    QString error;
};

inline Result analyse(const std::vector<extremes::Ticket>& tickets, double lnX, double width, int worlds = 199, int shapeWorlds = 99,
                      std::uint64_t seed = DefaultSeed)
{
    Result r;
    r.worlds = worlds;
    r.shapeWorlds = shapeWorlds;
    r.real = profiles(tickets, lnX);
    if (r.real.ranks.empty()) {
        r.error = QStringLiteral("Too few gaps listed per range to draw a profile (at least 3 ranks are needed).");
        return r;
    }
    if (r.real.rows.size() < std::size_t(DensityNeighbour) + 8) {
        r.error = QStringLiteral("Too few ranges with a full profile (at least 13 are needed).");
        return r;
    }
    if (!(width > 0)) {
        r.error = QStringLiteral("The range width is unknown, so Cramér ranges cannot be drawn.");
        return r;
    }
    extremes::Rng rng(seed);
    r.mapped = evenly(r.real.rows.size(), MaxMapTickets);
    Cloud mapped;
    for (const auto i : r.mapped) mapped.push_back(r.real.rows[i]);
    r.world = cramer(mapped.size(), r.real.ranks, width, lnX, rng);
    Cloud both = mapped;
    both.insert(both.end(), r.world.begin(), r.world.end());
    r.map = umap(standardised(both), seed);
    r.realDensity = density(standardised(mapped));
    if (r.realDensity.scores.empty()) {  // no typical distance: most of the ranges have the very same gaps
        r.error = QStringLiteral("Too many ranges list the same gaps, so their shapes cannot be compared.");
        return r;
    }
    std::vector<double> clump, isolation;
    for (int w = 0; w < worlds && !extremes::stopping; ++w) {
        const auto d = density(standardised(cramer(mapped.size(), r.real.ranks, width, lnX, rng)));
        clump.push_back(d.clumpiness);
        isolation.push_back(d.isolation);
    }
    r.clumpiness.c = nulls::compare(r.realDensity.clumpiness, clump);
    r.isolation.c = nulls::compare(r.realDensity.isolation, isolation);
    r.isolatedAbove = nulls::percentile(isolation, 0.95);
    r.shaped = evenly(r.real.rows.size(), MaxShapeTickets);
    Cloud shaped;
    for (const auto i : r.shaped) shaped.push_back(r.real.rows[i]);
    r.diagram = persistence(standardised(shaped));
    r.shapedMap = umap(standardised(shaped), seed);
    const auto real = summarise(r.diagram);
    for (int w = 0; w < shapeWorlds && !extremes::stopping; ++w) {
        const auto diagram = persistence(standardised(cramer(shaped.size(), r.real.ranks, width, lnX, rng)));
        if (w == 0) r.worldDiagram = diagram;
        const auto s = summarise(diagram);
        r.worldGroups.push_back(s.groups);
        r.worldLoops.push_back(s.loops);
    }
    r.groups.c = nulls::compare(real.groups, r.worldGroups);
    r.loops.c = nulls::compare(real.loops, r.worldLoops);
    auto looks = nulls::correctLooks({{"clumpiness", r.clumpiness.c.p}, {"isolation", r.isolation.c.p}, {"groups", r.groups.c.p}, {"loops", r.loops.c.p}});
    Verdict* all[] = {&r.clumpiness, &r.isolation, &r.groups, &r.loops};
    for (std::size_t i = 0; i < 4; ++i) {
        all[i]->adjustedSigmas = looks[i].adjustedSigmas;
        all[i]->adjustedZone = nulls::zoneName(looks[i].zone);
    }
    return r;
}

}  // namespace pgn::science::shapes
