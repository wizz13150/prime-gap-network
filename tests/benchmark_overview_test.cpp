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
            if (row[0] == "nvidia rtx 3080" && row[1].startsWith("beta73")) {
                steady = row[2] == "3" && row[3] == "1.84 billion positions per second" && row[4].startsWith("Steady") &&
                         row[5] == "2026-12-09 01:00 UTC";
            }
            if (row[0] == "nvidia rtx 3060 laptop") varies = row[4].startsWith("Varies by ± 20.0 %");
            if (row[1].startsWith("beta72")) few = row[4] == "Measure 2 more times to judge steadiness";
        }
        need(steady, "the RTX 3080 on beta73 is steady, typical 1.84 billion, latest 01:00");
        need(varies, "the laptop card varies by 20 %");
        need(few, "a single measurement asks for two more");
    } catch (const std::exception& error) {
        std::cerr << "FAIL benchmark overview after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "PASS benchmark overview: " << checks << " checks\n";
    return 0;
}
