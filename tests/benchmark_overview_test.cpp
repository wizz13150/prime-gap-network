// Benchmark tab · Overview rows from saved 30-second measurements.

#include "ui/benchmark_overview.h"

#include <QCoreApplication>

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
int checks = 0;
void need(bool ok, const std::string& why)
{
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
QJsonObject receipt(const QString& gpu, const QString& version, double rate, const QString& utc)
{
    return {{"schema", "pgn-source-window-benchmark-v1"}, {"observed_utc", utc}, {"positions_per_second", rate},
            {"profile", QJsonObject{{"gpu_name", gpu}, {"version", version}, {"engine_artifact_sha256", QString(64, QLatin1Char('a'))}}}};
}
}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        using pgn::ui::positionsPerSecondText;
        need(positionsPerSecondText(1.84e9) == "1.84 billion positions per second", positionsPerSecondText(1.84e9).toStdString());
        need(positionsPerSecondText(912e6) == "912 million positions per second", positionsPerSecondText(912e6).toStdString());
        need(positionsPerSecondText(42) == "42 positions per second", "small rate");
        need(positionsPerSecondText(-1) == "unknown", "negative rate");

        need(pgn::ui::benchmarkOverview({}).isEmpty(), "nothing saved: no row");
        QJsonArray saved{
            receipt("NVIDIA GeForce RTX 3080", "beta73", 1.84e9, "2026-12-08T22:00:00.000Z"),
            receipt("NVIDIA GeForce RTX 3080", "beta73", 1.85e9, "2026-12-08T20:00:00.000Z"),
            receipt("NVIDIA GeForce RTX 3080", "beta73", 1.83e9, "2026-12-09T01:00:00.000Z"),
            receipt("NVIDIA GeForce RTX 3080", "beta72", 1.70e9, "2026-12-07T01:00:00.000Z"),
            receipt("NVIDIA GeForce RTX 3060 Laptop GPU", "beta73", 5.0e8, "2026-12-09T02:00:00.000Z"),
            receipt("NVIDIA GeForce RTX 3060 Laptop GPU", "beta73", 6.0e8, "2026-12-09T02:10:00.000Z"),
            receipt("NVIDIA GeForce RTX 3060 Laptop GPU", "beta73", 4.0e8, "2026-12-09T02:20:00.000Z"),
            QJsonObject{{"schema", "something-else"}, {"positions_per_second", 1.0}},
            receipt("NVIDIA GeForce RTX 3080", "beta73", -5, "2026-12-09T03:00:00.000Z"),
        };
        const auto rows = pgn::ui::benchmarkOverview(saved);
        need(rows.size() == 3, "one row per card and engine: " + std::to_string(rows.size()));
        bool steady = false, varies = false, few = false;
        for (const auto& row : rows) {
            need(row.size() == 6, "six columns");
            if (row[0] == "RTX 3080" && row[1].startsWith("beta73")) {
                steady = row[2] == "3" && row[3] == "1.84 billion positions per second" && row[4].startsWith("Steady") &&
                         row[5] == pgn::ui::localDateText(QDateTime::fromString("2026-12-09T01:00:00Z", Qt::ISODate).toSecsSinceEpoch());
            }
            if (row[0] == "RTX 3060 Laptop GPU") varies = row[4].startsWith("Varies by ± 20.0 %");
            if (row[1].startsWith("beta72")) few = row[4] == "Measure 2 more times to judge steadiness";
        }
        need(steady, "the RTX 3080 on beta73 is steady, typical 1.84 billion, latest 01:00");
        need(varies, "the laptop card varies by 20 %");
        need(few, "a single measurement asks for two more");

        // The cards of the chart: the one measured last first, each with its runs in order and what is usual for its engine.
        using pgn::ui::benchmarkSpeedText;
        need(benchmarkSpeedText(2.625e12) == "2.625T pos/s" && benchmarkSpeedText(4.1e9, false) == "4.100G" && benchmarkSpeedText(200) == "200 pos/s" && benchmarkSpeedText(-1) == "unknown", "speeds in short");
        const auto cards = pgn::ui::benchmarkCards(saved);
        need(cards.size() == 2 && cards[0].name == "RTX 3060 Laptop GPU" && cards[1].name == "RTX 3080" && cards[1].runs.size() == 4, "one entry for each card");
        need(cards[1].runs.front().rate == 1.70e9 && cards[1].runs.back().rate == 1.83e9 && cards[1].usual == 1.84e9, "in order, and the usual speed is the one of the present engine");
        need(pgn::ui::benchmarkCards({}).isEmpty(), "no card without a measurement");

        // One mark: the card against itself, and nothing invented.
        using pgn::ui::benchmarkNote;
        const auto card = [](const QString& name, const QString& id, const QString& engine, double rate, int hour) {
            auto r = receipt(name, engine, rate, QString("2026-12-09T%1:00:00.000Z").arg(hour, 2, 10, QLatin1Char('0')));
            auto p = r.value("profile").toObject(); p.insert("gpu_uuid", id); r.insert("profile", p); return r;
        };
        need(benchmarkNote({}).card.isEmpty(), "nothing measured: no mark");
        const auto first = benchmarkNote({card("RTX 3080", "a", "e1", 1e9, 1)});
        need(first.mark.isEmpty() && first.verdict.startsWith("First measurement") && first.details.size() == 1, "a first measurement has no mark");
        QJsonArray runs{card("RTX 3080", "a", "e1", 1.00e9, 1), card("RTX 3080", "a", "e1", 1.02e9, 3), card("RTX 3080", "a", "e1", 0.98e9, 2)};
        auto same = runs; same.prepend(card("RTX 3080", "a", "e1", 1.02e9, 5));
        need(benchmarkNote(same).mark == "1020" && benchmarkNote(same).trend == 0 && benchmarkNote(same).verdict == "As fast as usual", "two percent is no gain");
        auto slow = runs; slow.prepend(card("RTX 3080", "a", "e1", 0.8e9, 5)); slow.append(card("RTX 3080", "b", "e1", 0.4e9, 4));
        const auto fell = benchmarkNote(slow);
        need(fell.mark == "800" && fell.trend == -1 && fell.verdict == "20.0 % slower than usual", fell.verdict.toStdString());
        need(fell.details.size() == 3 && fell.details[1].contains("its 3 earlier measurements") && fell.details[2] == "2.00 times the speed of the RTX 3080 of this computer", "the twin card is another card");
        auto engine = runs; engine.prepend(card("RTX 3080", "a", "e2", 1.1e9, 6));
        need(benchmarkNote(engine).mark == "1100" && benchmarkNote(engine).details[1].contains("another version of the engine"), "another engine is said");
        engine.prepend(card("RTX 3080", "a", "e2", 1.1e9, 7));
        need(benchmarkNote(engine).mark == "1000" && benchmarkNote(engine).details[1].contains("its 1 earlier measurement") && !benchmarkNote(engine).details[1].contains("another"), "then the same engine is enough");
    } catch (const std::exception& error) {
        std::cerr << "FAIL benchmark overview after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "PASS benchmark overview: " << checks << " checks\n";
    return 0;
}
