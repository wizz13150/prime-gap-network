// Benchmark tab · the score model (study of 9 Dec 2026, plan step 2): known series, a spoiled pass,
// the spread rule, the verdicts, the Gold range, the sentences.

#include "mining/benchmark_score.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace pgn::mining::bench;

namespace {
int checks = 0;
void need(bool ok, const std::string& why)
{
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }
}  // namespace

int main()
{
    try {
        need(near(median({3, 1, 2}), 2, 1e-12) && near(median({4, 1, 3, 2}), 2.5, 1e-12), "median");
        need(near(medianAbsoluteDeviation({1, 2, 3, 4, 100}), 1, 1e-12), "median absolute deviation ignores an outlier");

        // Five steady passes.
        const auto steady = measure({{100}, {101}, {99}, {100.5}, {99.5}});
        need(steady.kept == 5 && near(steady.rate, 100, 1e-9) && steady.valid && steady.spreadPercent < 1, "steady passes");
        // A pass spoiled by Windows Update does not move the median.
        const auto spoiled = measure({{100}, {101}, {40}, {100.5}, {99.5}});
        need(near(spoiled.rate, 100, 1e-9) && spoiled.valid, "one spoiled pass leaves the median");
        // A pass during which another application used the CPU is set aside, and counted.
        const auto busy = measure({{100}, {101, 0.4}, {99}, {100.5}, {99.5}});
        need(busy.kept == 4 && busy.discarded == 1, "a busy pass is discarded");
        // Spread 3.1 %: unstable, the bench adds passes (at most 2), then keeps the result locally.
        const std::vector<Pass> wobbly{{100}, {103.1}, {96.9}, {103.1}, {96.9}};
        const auto w = measure(wobbly);
        need(near(w.spreadPercent, 3.1, 1e-9) && !w.valid, "3.1 % spread is unstable");
        need(needsAnotherPass(wobbly, 5), "first extra pass");
        auto more = wobbly;
        more.push_back({103.1});
        more.push_back({96.9});
        need(!needsAnotherPass(more, 5), "at most two extra passes");
        need(!needsAnotherPass({{100}, {101}, {99}, {100.5}, {99.5}}, 5), "a steady trial needs no extra pass");

        // Verdicts.
        const auto drifting = measure({{100}, {97}, {94}, {91}, {88}});
        need(near(drifting.driftPercent, 12, 1e-9), "12 % drift");
        need(verdict(drifting.driftPercent, 0) == Verdict::Throttled, "12 % drift is throttled");
        need(verdict(5, 0) == Verdict::Warming && verdict(1, 0.1) == Verdict::Warming, "warming");
        need(verdict(1, 0.3) == Verdict::Throttled, "a limit a third of the time is throttled");
        need(verdict(1, 0) == Verdict::Stable, "stable");
        need(ranked(steady, Verdict::Stable, {}) && !ranked(steady, Verdict::Throttled, {}) &&
                 !ranked(steady, Verdict::Stable, {false, false}) && !ranked(w, Verdict::Stable, {}),
             "only a valid, unthrottled result on mains is ranked by default");

        need(near(holdingPercent({96, 95, 97}, 100), 96, 1e-9), "holding");
        need(near(score(2e9, 1e9), 2000, 1e-9) && std::isnan(score(1, 0)), "score against the reference");

        // The Gold range of a lottery: 0.105 and 2.3 times the mean.
        need(near(GoldLow, 0.105, 0.001) && near(GoldHigh, 2.303, 0.001), "Gold range factors");
        need(duration(250) == "4 min 10 s" && duration(59) == "59 s" && duration(8 * 3600) == "8 hours" &&
                 duration(3 * 86400) == "3 days" && duration(3600) == "1 hour",
             "durations: " + duration(250));
        // 1e9 positions per second, tickets of 250e9 positions, one Gold per 2.592e14 positions: 3 days.
        const auto m = meaning(1e9, 250e9, 1.0 / 2.592e14, {5e8, 2e9, 9e8, 1.5e9});
        need(m.ticket == "One ticket in 4 min 10 s.", m.ticket);
        need(m.gold == "One Gold every 3 days or so, mining nonstop.", m.gold);
        need(m.goldRange.rfind("Most often between 8 hours and 7 days.", 0) == 0, m.goldRange);
        need(m.rank == "Faster than 50% of measured machines.", m.rank);
        const auto offline = meaning(1e9, 250e9, std::nullopt, {});
        need(offline.gold.empty() && offline.rank.rfind("Connect to the network", 0) == 0, "no density is invented offline");
    } catch (const std::exception& error) {
        std::cerr << "FAIL benchmark score after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "PASS benchmark score: " << checks << " checks\n";
    return 0;
}
