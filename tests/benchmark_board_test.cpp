// Benchmark tab · the local community board (study of 9 Dec 2026, plan step 8).

#include "mining/benchmark_board.h"

#include <chrono>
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
BoardEntry entry(const std::string& owner, const std::string& model, double score, std::int64_t height = 100,
                 std::int64_t created = 1000, const std::string& workload = "W1")
{
    BoardEntry e;
    e.owner = owner;
    e.fingerprint = "machine-" + owner;
    e.workload = workload;
    e.anchorHeight = height;
    e.createdMs = created;
    e.model = model;
    e.score = score;
    return e;
}
}  // namespace

int main()
{
    try {
        // Two results with the same unique key: one is kept, the most recent, whatever the arrival order.
        Board a, b;
        const auto older = entry("k1", "nvidia rtx 3080", 1000, 100), newer = entry("k1", "nvidia rtx 3080", 1100, 120);
        need(a.receive(older) && a.receive(newer) && a.size() == 1, "same key: one result");
        need(b.receive(newer) && !b.receive(older) && b.size() == 1, "an older copy arriving later is refused");
        need(a.models("W1")[0].median == 1100 && b.models("W1")[0].median == 1100, "the most recent wins in both orders");
        auto sameHeight = newer;
        sameHeight.createdMs += 5;
        sameHeight.score = 1200;
        need(a.receive(sameHeight) && a.models("W1")[0].median == 1200, "same anchor: the signed date decides");

        // Withdrawal, and no resurrection.
        a.withdraw("k1", "machine-k1", "W1", 130, 0);
        need(a.size() == 0 && !a.receive(newer), "withdrawn, and the older copy stays out");
        need(a.receive(entry("k1", "nvidia rtx 3080", 1300, 140)), "a result signed after the withdrawal comes back");

        // Lifetime of 180 days.
        Board life;
        life.receive(entry("k1", "m", 10, 1, 0));
        life.receive(entry("k2", "m", 10, 1, LifetimeMs));
        life.expire(LifetimeMs + 1);
        need(life.size() == 1, "results older than 180 days expire");

        // Per model: a cheater does not move the median; slow machines are not set aside.
        Board board({{"W1", 50000}});
        for (int i = 0; i < 8; ++i) board.receive(entry("k" + std::to_string(i), "nvidia rtx 4070", 2000 + 10 * i));
        const auto cheater = entry("cheat", "nvidia rtx 4070", 4000);
        const auto slow = entry("dusty", "nvidia rtx 4070", 900);
        board.receive(cheater);
        board.receive(slow);
        const auto m = board.models("W1");
        need(m.size() == 1 && m[0].median == 2030 && m[0].machines == 10, "median " + std::to_string(m[0].median));
        need(board.standing(cheater) == Standing::ToCheck, "far above the model: to check");
        need(board.standing(slow) == Standing::Ranked, "a slow machine stays ranked");
        const auto absurd = entry("liar", "nvidia rtx 4070", 900000);
        board.receive(absurd);
        need(board.standing(absurd) == Standing::Implausible, "above the physical ceiling: implausible");
        need(board.models("W1")[0].median == 2030, "neither the cheater nor the liar moves the median");

        // Ranking: only ranked results, the same workload; flags keep a result out by default.
        auto throttled = entry("hot", "nvidia rtx 4070", 1990);
        throttled.throttled = true;
        board.receive(throttled);
        need(board.standing(throttled) == Standing::Unranked, "a throttled result is out of the default ranking");
        need(std::abs(board.rankPercent("W1", 2035) - 100.0 * 5 / 9) < 1e-9, "rank among ranked machines");
        board.receive(entry("w2", "nvidia rtx 4070", 99999, 100, 1000, "W2"));
        need(board.models("W1")[0].machines == 11 && board.models("W2").size() == 1, "W1 and W2 never mix");
        need(board.rankPercent("W3", 100) < 0, "nobody ranked in an unknown workload");

        // Few measurements.
        Board few;
        few.receive(entry("a", "amd rx 7900 xtx", 1500));
        few.receive(entry("b", "amd rx 7900 xtx", 1520));
        need(few.models("W1")[0].fewMeasurements, "fewer than 3 distinct keys: few measurements");

        // 10,000 entries in under a second.
        Board large({{"W1", 1e9}});
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 10000; ++i) large.receive(entry("key" + std::to_string(i), "model " + std::to_string(i % 40), 1000 + i % 997));
        (void)large.models("W1");
        (void)large.rankPercent("W1", 1500);
        const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        need(large.size() == 10000 && ms < 1000, "10,000 entries in " + std::to_string(ms) + " ms");
    } catch (const std::exception& error) {
        std::cerr << "FAIL benchmark board after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "PASS benchmark board: " << checks << " checks\n";
    return 0;
}
