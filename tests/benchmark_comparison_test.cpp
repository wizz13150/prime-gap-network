// Benchmark tab · the Comparison screen's figures (plan step 9).
#include "mining/benchmark_comparison.h"

#include <iostream>

using namespace pgn::mining::bench;

namespace {
int failed = 0, checks = 0;
void check(bool ok, const std::string& what)
{
    ++checks;
    if (!ok) { ++failed; std::cout << "FAIL " << what << std::endl; }
}
QJsonObject device(const char* vendor, const char* model) { return {{"vendor", vendor}, {"model", model}}; }
QJsonObject result(const QString& owner, const QString& machine, const char* gpuModel, double gpuScore, double cpuScore,
                   qint64 height = 100, const char* power = "mains", QJsonArray flags = {})
{
    QJsonObject gpuCard = device("NVIDIA", gpuModel);
    gpuCard.insert("vram_gb", 10);
    QJsonObject cpu = device("AMD", "Ryzen 7 5800X");
    cpu.insert("threads", 16);
    return {{"sender_script", owner}, {"created_ms", 1000.0 * height}, {"anchor", QJsonObject{{"height", height}}},
            {"workload", QJsonObject{{"id", "W1"}}},
            {"machine", QJsonObject{{"fingerprint", machine}, {"power", power}, {"cpu", cpu}, {"gpu", QJsonArray{gpuCard}}}},
            {"cpu", QJsonObject{{"score", cpuScore}}},
            {"gpu", QJsonArray{QJsonObject{{"index", 0}, {"score", gpuScore}}}},
            {"combined", QJsonObject{{"score", gpuScore + cpuScore}}},
            {"flags", flags}};
}
}  // namespace

int main()
{
    // One document gives three entries, one per trial, never mixed.
    const auto e = boardEntries(result("k1", "m1", "GeForce RTX 3080", 1500, 300), true);
    check(e.size() == 3, "three trials, three entries");
    check(e[0].workload == "W1/cpu" && e[0].model == "amd ryzen 7 5800x" && e[0].score == 300, "CPU entry");
    check(e[1].workload == "W1/gpu" && e[1].model == "nvidia geforce rtx 3080" && e[1].fingerprint == "m1#0", "GPU entry, per card");
    check(e[2].workload == "W1/combined" && e[2].model == "amd ryzen 7 5800x + nvidia geforce rtx 3080", "combined entry");
    check(!e[0].battery && !e[0].throttled && !e[0].unstable && e[0].anchorHeight == 100, "plain machine");
    const auto laptop = boardEntries(result("k9", "m9", "GeForce RTX 3080", 1400, 200, 100, "battery", {"battery", "throttled"}), true);
    check(laptop[1].battery && laptop[1].throttled, "battery and throttling carried");

    Board board;
    const char* models[] = {"GeForce RTX 3080", "GeForce RTX 3080", "GeForce RTX 3080", "GeForce RTX 4090", "GeForce GTX 1660"};
    const double scores[] = {1500, 1480, 1520, 3100, 420};
    for (int i = 0; i < 5; ++i)
        for (const auto& x : boardEntries(result(QString("k%1").arg(i), QString("m%1").arg(i), models[i], scores[i], 300), true))
            board.receive(x);
    for (const auto& x : laptop) board.receive(x);

    const auto mine = boardEntries(result("k0", "m0", "GeForce RTX 3080", 1500, 300), true)[1];
    const auto all = compare(board, "W1/gpu", {}, mine);
    check(all.bands.size() == 3, "one band per GPU model");
    check(all.bands[0].model == "nvidia geforce rtx 4090" && all.bands[2].model == "nvidia geforce gtx 1660", "fastest first");
    check(all.bands[1].mine && !all.bands[0].mine, "my model is marked");
    check(all.bands[1].machines == 4 && all.bands[1].keys == 4, "the battery laptop counts as a machine of its model");
    check(all.mineStanding == Standing::Ranked && all.mineScore == 1500.0, "my result is ranked");
    // Ranked: 1480, 1500, 1520, 3100, 420 (the battery laptop is not ranked). Slower than 1500: 1480 and 420.
    check(qRound(all.minePercent) == 40, "faster than 40 % of ranked machines");
    check(mineSentence(all) == "Faster than 40 % of ranked machines.", mineSentence(all).toStdString());

    const auto search = compare(board, "W1/gpu", "4090", mine);
    check(search.bands.size() == 2, "a search keeps matching models and mine");
    check(search.bands[0].model == "nvidia geforce rtx 4090" && search.bands[1].mine, "my machine stays in view");

    const auto cpu = compare(board, "W1/cpu", {}, mine);
    check(cpu.bands.size() == 1 && !cpu.bands[0].mine && !cpu.mineScore, "trials never mix: my GPU result is not on the CPU board");
    check(mineSentence(cpu) == "Run the benchmark to see your machine here.", "nothing of mine on this trial");

    const auto unranked = compare(board, "W1/gpu", {}, laptop[1]);
    check(unranked.mineStanding == Standing::Unranked && unranked.minePercent < 0, "battery result is not ranked");
    check(mineSentence(unranked).startsWith("Not ranked"), "and says why");

    check(compare(Board{}, "W1/gpu", {}, std::nullopt).empty(), "empty board, no band");

    std::cout << (failed ? "FAILED benchmark comparison" : "PASS benchmark comparison") << " · " << checks << " checks" << std::endl;
    return failed ? 1 : 0;
}
