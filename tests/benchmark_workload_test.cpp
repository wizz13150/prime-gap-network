// Benchmark tab · the shipped W1 CPU table: its digest, its slices, and refusal of any change. No hardware.
#include "mining/benchmark_workload.h"

#include <QCoreApplication>
#include <QFile>

#include <iostream>

#define REQUIRE(x) do { if (!(x)) { std::cerr << "FAIL line " << __LINE__ << ": " << #x << '\n'; return 1; } } while (0)

using namespace pgn::mining::bench;

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QString path = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("data/benchmark/W1-cpu.json");
    QFile f(path);
    REQUIRE(f.open(QIODevice::ReadOnly));
    const auto bytes = f.readAll();
    int checks = 0;

    // 1. The shipped table: the digest made on ALEX and made again on WIZZ (10 Dec 2026).
    QString why;
    const auto w = parseCpuWorkload(bytes, &why);
    REQUIRE(w);
    REQUIRE(w->sha256 == "b34dd56c8e16fb3a611b374f52e0dcb2f08a65b85255f14dc4e6a978f31b0116");
    REQUIRE(w->id == "W1" && w->slicePositions == 10000000000LL && w->slices.size() == 64);
    checks += 3;

    // 2. Every slice is in the controller's domain, of the table's width, with a known answer.
    for (const auto& s : w->slices) {
        REQUIRE(sliceWidth(s.start, s.end) == 10000000000LL);
        REQUIRE(!s.counts.isEmpty());
        ++checks;
    }

    // 3. The plan of a run: five passes over the table's slices.
    const auto p = cpuPlan(*w);
    REQUIRE(p.passes == 5 && p.slices.size() == 64 && p.slices[0].start == w->slices[0].start);
    ++checks;

    // 4. One changed answer, one moved slice, one added field, one changed digest: all refused.
    auto changed = [&](const QByteArray& from, const QByteArray& to) {
        auto b = bytes;
        const auto at = b.indexOf(from);
        return at < 0 ? QByteArray() : b.replace(at, from.size(), to);
    };
    const auto answer = changed("\"counts\": [\n    \"1\"", "\"counts\": [\n    \"2\"");
    REQUIRE(!answer.isEmpty() && !parseCpuWorkload(answer, &why) && why.contains("digest"));
    const auto moved = changed("\"start\": \"150002252556414163251\"", "\"start\": \"150002252556414163252\"");
    REQUIRE(!moved.isEmpty() && !parseCpuWorkload(moved));
    const auto extra = changed("\"schema\":", "\"extra\": 1,\n \"schema\":");
    REQUIRE(!extra.isEmpty() && !parseCpuWorkload(extra, &why) && why.contains("fields"));
    const auto digest = changed("b34dd56c", "b34dd56d");
    REQUIRE(!digest.isEmpty() && !parseCpuWorkload(digest));
    checks += 4;

    // 5. A table whose digest is recomputed after a change is still refused if a slice loses its gap or answer.
    {
        auto t = QJsonDocument::fromJson(bytes).object();
        auto slices = t.value("slices").toArray();
        auto s = slices[0].toObject();
        s.insert("counts", QJsonArray{"0"});
        slices[0] = s;
        t.insert("slices", slices);
        t.insert("sha256", workloadDigest(t));
        REQUIRE(!parseCpuWorkload(QJsonDocument(t).toJson(), &why) && why.contains("answer"));
        s.insert("counts", QJsonArray{"1"});
        auto a = s.value("anchor").toObject();
        a.insert("lower_prime", "150002252566414163251");   // the slice's end: outside
        s.insert("anchor", a);
        slices[0] = s;
        t.insert("slices", slices);
        t.insert("sha256", workloadDigest(t));
        REQUIRE(!parseCpuWorkload(QJsonDocument(t).toJson(), &why) && why.contains("gap"));
        checks += 2;
    }

    // 6. No table: a reason, never a crash.
    REQUIRE(!loadCpuWorkload("does-not-exist.json", &why) && why.contains("missing"));
    ++checks;

    std::cout << "PASS benchmark workload: " << checks << " checks\n";
    return 0;
}
