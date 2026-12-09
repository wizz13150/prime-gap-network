#pragma once
// Merit over your tickets (study of 9 Dec 2026, step 9): the merit (gap / ln p) of each ticket's largest gap, in
// order (the block that published it, or the position on the number line for your own reports), and whether the
// order matters: a drift, a memory from one ticket to the next, a lucky streak. Null model: the same merits in a
// shuffled order. Four statistics, corrected together.

#include "science/gap_extremes.h"
#include "science/null_models.h"

#include <QString>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <utility>
#include <vector>

namespace pgn::science::merits {

inline constexpr int MinTickets = 20;
inline constexpr std::uint64_t DefaultSeed = 20261209;

// Least-squares slope of the values against their rank, per 100 tickets.
inline double slope(const std::vector<double>& v)
{
    const double n = double(v.size());
    if (n < 3) return std::nan("");
    const double mx = (n - 1) / 2;
    double my = 0;
    for (const double y : v) my += y;
    my /= n;
    double sxy = 0, sxx = 0;
    for (std::size_t i = 0; i < v.size(); ++i) {
        sxy += (double(i) - mx) * (v[i] - my);
        sxx += (double(i) - mx) * (double(i) - mx);
    }
    return sxx > 0 ? 100 * sxy / sxx : std::nan("");
}

// The best mean of `window` consecutive values: the luckiest streak.
inline double bestWindow(const std::vector<double>& v, std::size_t window)
{
    if (window == 0 || v.size() < window) return std::nan("");
    double s = std::accumulate(v.begin(), v.begin() + std::ptrdiff_t(window), 0.0), best = s;
    for (std::size_t i = window; i < v.size(); ++i) {
        s += v[i] - v[i - window];
        best = std::max(best, s);
    }
    return best / double(window);
}

inline std::vector<double> rolling(const std::vector<double>& v, std::size_t window)
{
    std::vector<double> out;
    if (window == 0 || v.size() < window) return out;
    double s = std::accumulate(v.begin(), v.begin() + std::ptrdiff_t(window), 0.0);
    out.push_back(s / double(window));
    for (std::size_t i = window; i < v.size(); ++i) {
        s += v[i] - v[i - window];
        out.push_back(s / double(window));
    }
    return out;
}

struct Statistic {
    const char* key = "";
    nulls::Comparison c;
    double adjustedSigmas = std::nan("");
    const char* adjustedZone = "";
};

struct Result {
    std::vector<double> order, merit;  // sorted by order
    std::size_t window = 0;            // tickets per rolling mean
    std::vector<double> mean, low, high;  // rolling mean, and the 95 % band of the shuffled orders
    double median = std::nan("");
    std::array<Statistic, 4> stats;    // slope, lag-1 correlation, longest run above the median, best window
    int worlds = 0;
    QString error;
};

inline Result analyse(std::vector<std::pair<double, double>> tickets, int worlds = 199, std::uint64_t seed = DefaultSeed)
{
    Result r;
    r.worlds = worlds;
    tickets.erase(std::remove_if(tickets.begin(), tickets.end(),
                                 [](const auto& t) { return !std::isfinite(t.first) || !std::isfinite(t.second) || t.second <= 0; }),
                  tickets.end());
    if (tickets.empty()) {
        r.error = QStringLiteral("No ticket with a known largest gap yet.");
        return r;
    }
    if (int(tickets.size()) < MinTickets) {
        r.error = QStringLiteral("Only %1 tickets: at least %2 are needed to tell an order from chance.").arg(tickets.size()).arg(MinTickets);
        for (const auto& [o, m] : tickets) {
            r.order.push_back(o);
            r.merit.push_back(m);
        }
        return r;
    }
    std::stable_sort(tickets.begin(), tickets.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [o, m] : tickets) {
        r.order.push_back(o);
        r.merit.push_back(m);
    }
    auto sorted = r.merit;
    std::sort(sorted.begin(), sorted.end());
    r.median = nulls::percentile(sorted, 0.5);
    r.window = std::clamp<std::size_t>(r.merit.size() / 10, 5, 50);
    const double median = r.median;
    const std::size_t window = r.window;
    const std::array<std::function<double(const std::vector<double>&)>, 4> statistics = {
        [](const std::vector<double>& v) { return slope(v); },
        [](const std::vector<double>& v) { return nulls::lagCorrelation(v, 1); },
        [median](const std::vector<double>& v) { return double(nulls::longestRunAbove(v, median)); },
        [window](const std::vector<double>& v) { return bestWindow(v, window); },
    };
    static const char* keys[] = {"slope", "lag1", "run", "window"};
    // One set of shuffled orders for every statistic and for the band.
    extremes::Rng pick(seed);
    std::array<std::vector<double>, 4> values;
    r.mean = rolling(r.merit, window);
    std::vector<std::vector<double>> bands(r.mean.size());
    auto world = r.merit;
    for (int w = 0; w < worlds; ++w) {
        nulls::shuffle(world, pick);
        for (std::size_t k = 0; k < statistics.size(); ++k) values[k].push_back(statistics[k](world));
        const auto m = rolling(world, window);
        for (std::size_t i = 0; i < m.size(); ++i) bands[i].push_back(m[i]);
    }
    for (auto& b : bands) {
        std::sort(b.begin(), b.end());
        r.low.push_back(nulls::percentile(b, 0.025));
        r.high.push_back(nulls::percentile(b, 0.975));
    }
    std::vector<nulls::Look> looks;
    for (std::size_t k = 0; k < statistics.size(); ++k) {
        r.stats[k].key = keys[k];
        r.stats[k].c = nulls::compare(statistics[k](r.merit), values[k]);
        looks.push_back({keys[k], r.stats[k].c.p});
    }
    looks = nulls::correctLooks(looks);
    for (std::size_t k = 0; k < statistics.size(); ++k) {
        r.stats[k].adjustedSigmas = looks[k].adjustedSigmas;
        r.stats[k].adjustedZone = nulls::zoneName(looks[k].zone);
    }
    return r;
}

}  // namespace pgn::science::merits
