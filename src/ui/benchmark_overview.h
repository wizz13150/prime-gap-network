#pragma once
// Benchmark tab · Overview (study of 9 Dec 2026, section 1: "works; unreadable for a miner"). The 30-second
// measurements the tab already saves (runtime/benchmarks, schema pgn-source-window-benchmark-v1) are grouped by
// card and engine, and said in plain words: the comparable card name, the typical rate (median), and whether
// the measurements agree with each other. Real saved measurements only: nothing is estimated, nothing is
// published.

#include "mining/benchmark_hardware.h"
#include "mining/benchmark_score.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <vector>

namespace pgn::ui {

// "1.84 billion positions per second": three significant figures and a word a person reads.
inline QString positionsPerSecondText(double rate)
{
    if (!(rate >= 0) || !std::isfinite(rate)) return QStringLiteral("unknown");
    static const struct { double scale; const char* word; } units[] = {
        {1e12, "trillion"}, {1e9, "billion"}, {1e6, "million"}, {1e3, "thousand"}};
    for (const auto& u : units)
        if (rate >= u.scale) return QString::number(rate / u.scale, 'g', 3) + ' ' + u.word + " positions per second";
    return QString::number(rate, 'g', 3) + " positions per second";
}

// Rows: hardware, engine, measurements, typical rate, steadiness, latest UTC. Receipts in any order.
inline QList<QStringList> benchmarkOverview(const QJsonArray& receipts)
{
    struct Point { QDateTime at; double rate; };
    QMap<QString, std::vector<Point>> groups;
    QMap<QString, QPair<QString, QString>> names;
    for (const auto& value : receipts) {
        const auto r = value.toObject();
        if (r.value("schema").toString() != QLatin1String("pgn-source-window-benchmark-v1")) continue;
        const double rate = r.value("positions_per_second").toDouble(-1);
        if (!(rate > 0) || !std::isfinite(rate)) continue;
        const auto profile = r.value("profile").toObject();
        const auto card = pgn::mining::bench::normalizeGpu(profile.value("gpu_name").toString());
        const auto hardware = card.vendor == QLatin1String("other") ? card.model : card.vendor + ' ' + card.model;
        auto engine = profile.value("version").toString();
        const auto artifact = profile.value("engine_artifact_sha256").toString();
        if (engine.isEmpty()) engine = QStringLiteral("unknown engine");
        if (!artifact.isEmpty()) engine += " · " + artifact.left(12);
        const auto key = hardware + '\n' + engine;
        names[key] = {hardware, engine};
        groups[key].push_back({QDateTime::fromString(r.value("observed_utc").toString(), Qt::ISODateWithMs), rate});
    }
    QList<QStringList> rows;
    for (auto it = groups.begin(); it != groups.end(); ++it) {
        auto points = it.value();
        std::sort(points.begin(), points.end(), [](const Point& a, const Point& b) { return a.at < b.at; });
        std::vector<double> rates;
        for (const auto& p : points) rates.push_back(p.rate);
        const double typical = pgn::mining::bench::median(rates);
        const double spread = 100 * pgn::mining::bench::medianAbsoluteDeviation(rates) / typical;
        const int n = int(rates.size());
        QString steadiness;
        if (n < 3)
            steadiness = QStringLiteral("Measure %1 more time%2 to judge steadiness").arg(3 - n).arg(3 - n == 1 ? "" : "s");
        else if (spread <= pgn::mining::bench::MaxSpreadPercent)
            steadiness = QStringLiteral("Steady: measurements agree within ± %1 %").arg(spread, 0, 'f', 1);
        else
            steadiness = QStringLiteral("Varies by ± %1 %: close other applications, let the card cool, measure again").arg(spread, 0, 'f', 1);
        const auto latest = points.back().at.isValid() ? points.back().at.toUTC().toString(QStringLiteral("yyyy-MM-dd HH:mm 'UTC'")) : QStringLiteral("unknown");
        rows.append({names[it.key()].first, names[it.key()].second, QString::number(n), positionsPerSecondText(typical), steadiness, latest});
    }
    return rows;
}

// One mark for the last card measured. Horizon holds no figure of cards measured elsewhere, so the mark compares the card
// with itself: 1000 is the middle of its earlier measurements. Then the other cards of this computer, by their own middles.
struct BenchmarkNote {
    QString mark;        // empty while there is nothing to compare with
    QString card;
    QString verdict;
    QStringList details;
    int trend = 0;       // 1 faster than usual, -1 slower
};
inline BenchmarkNote benchmarkNote(const QJsonArray& receipts)
{
    struct Run { QDateTime at; double rate; QString card, name, engine; };
    std::vector<Run> runs;
    for (const auto& value : receipts) {
        const auto r = value.toObject();
        const double rate = r.value("positions_per_second").toDouble(-1);
        const auto at = QDateTime::fromString(r.value("observed_utc").toString(), Qt::ISODateWithMs);
        if (r.value("schema").toString() != QLatin1String("pgn-source-window-benchmark-v1") || !(rate > 0) || !std::isfinite(rate) || !at.isValid()) continue;
        const auto profile = r.value("profile").toObject();
        auto name = profile.value("gpu_name").toString().simplified();
        if (name.isEmpty()) name = QStringLiteral("Unknown card");
        const auto id = profile.value("gpu_uuid").toString();
        runs.push_back({at, rate, id.isEmpty() ? name : id, name, profile.value("version").toString() + profile.value("engine_artifact_sha256").toString()});
    }
    if (runs.empty()) return {};
    std::stable_sort(runs.begin(), runs.end(), [](const Run& a, const Run& b) { return a.at < b.at; });
    const auto last = runs.back();
    std::vector<double> before, otherEngine;
    QMap<QString, std::vector<double>> others;
    QMap<QString, QString> names;
    for (std::size_t i = 0; i + 1 < runs.size(); ++i) {
        const auto& run = runs[i];
        if (run.card != last.card) { others[run.card].push_back(run.rate); names[run.card] = run.name; }
        else (run.engine == last.engine ? before : otherEngine).push_back(run.rate);
    }
    BenchmarkNote note{{}, last.name, {}, {positionsPerSecondText(last.rate)}, 0};
    const bool engineChanged = before.empty() && !otherEngine.empty();
    if (engineChanged) before = otherEngine;
    if (before.empty()) note.verdict = QStringLiteral("First measurement of this card. The next one will be compared with it.");
    else {
        const double usual = pgn::mining::bench::median(before), percent = 100 * (last.rate / usual - 1);
        // Closer than its measurements usually are to each other, or than 3 %: the same speed, not a gain.
        const double noise = std::max(pgn::mining::bench::MaxSpreadPercent, 100 * pgn::mining::bench::medianAbsoluteDeviation(before) / usual);
        note.trend = percent > noise ? 1 : percent < -noise ? -1 : 0;
        note.mark = QString::number(std::llround(pgn::mining::bench::ReferenceScore * last.rate / usual));
        note.verdict = !note.trend ? QStringLiteral("As fast as usual")
            : QStringLiteral("%1 % %2 than usual").arg(std::abs(percent), 0, 'f', 1).arg(note.trend > 0 ? "faster" : "slower");
        note.details.append(QStringLiteral("1000 is the middle of its %1 earlier measurement%2%3").arg(before.size()).arg(before.size() == 1 ? "" : "s")
            .arg(engineChanged ? QStringLiteral(", made with another version of the engine") : QString{}));
    }
    for (auto it = others.begin(); it != others.end(); ++it) {
        const double times = last.rate / pgn::mining::bench::median(it.value());
        note.details.append(QStringLiteral("%1 times the speed of the %2 of this computer").arg(times, 0, 'f', 2).arg(names[it.key()]));
    }
    return note;
}

}  // namespace pgn::ui
