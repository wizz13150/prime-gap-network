"""C27. An archive can lag the chart. Never stamp an unmatched reading with another block's time."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import ROOT, build


PROBE = r"""
#include "ui/network_series_chart.h"
#include <QMouseEvent>
#include "ui/network_metrics_caption.h"
#include <QApplication>
#include <QPixmap>
#include <iostream>

using namespace pgn::ui;
#define REQUIRE(x) do { if (!(x)) { std::cerr << __LINE__ << " failed: " << #x << '\n'; return 1; } } while (0)

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    constexpr qint64 origin = 1793550000;
    const QString genesis(64, 'a');
    auto snapshot = [&](int first) {
        QJsonArray points;
        for (int h = first; h <= 3; ++h)
            points.append(QJsonObject{{"time", origin + h * 600}, {"height", h}, {"hash", QString(64, char('a' + h))},
                                      {"gold_count", h}, {"merit_target_q16", 28 * 65536}, {"window_seconds", 600},
                                      {"reported_positions", "1000"}, {"audited_positions", "0"}});
        return QJsonObject{{"schema", "PGN_NETWORK_METRICS_V1"}, {"height", 3}, {"bestblockhash", QString(64, 'd')},
                           {"genesis", genesis}, {"points", points}, {"median_time_past", origin + 1800},
                           {"rate_scope", "reported_search_positions_per_chain_second_excludes_audits"},
                           {"audit_validation_scope", "historical_reports_qualified_at_snapshot_tip"},
                           {"window_seconds", 600}, {"span_seconds", 86400}};
    };
    auto archive = std::make_shared<pgn::wallet::DifficultySeries>();
    archive->genesis = genesis;
    archive->tipHash = QString(64, 'd');
    archive->complete = true;
    archive->points.resize(4);
    for (int h = 1; h <= 3; ++h) {
        auto &point = archive->points[h];
        point.medianTime = origin + h * 600;
        point.time = point.medianTime + 3600;
        point.meritQ16 = 28 * 65536;
        point.value = 28.;
    }
    const auto data = snapshot(1);
    REQUIRE(pgn::wallet::validateNetworkMetrics(data, genesis).isEmpty());
    const auto medianMs = (origin + 1800) * 1000;
    const auto headerMs = medianMs + 3600000;
    NetworkSeriesChart chart;
    chart.resize(900, 380);
    chart.setSnapshot(data);
    REQUIRE(chart.tipTimeMs() == medianMs);
    chart.setBlockDifficulty(archive);
    REQUIRE(chart.tipTimeMs() == headerMs);
    const auto utc = QDateTime::fromMSecsSinceEpoch(headerMs, QTimeZone::utc());
    for (bool useUtc : {true, false, true}) {
        chart.setUtc(useUtc);
        REQUIRE(!chart.grab().isNull());
        REQUIRE(chart.utc() == useUtc && chart.tipTimeMs() == headerMs);
        const auto instant = useUtc ? utc : utc.toLocalTime();
        const auto zone = useUtc ? " UTC" : "";
        const auto caption = networkMetricsCaption(data, {}, utc.addSecs(60), useUtc, chart.tipTimeMs());
        REQUIRE(caption.contains(QLocale::c().toString(instant, "d MMM HH:mm") + zone));
        REQUIRE(caption.contains("UTC") == useUtc && !caption.contains("Historical"));
        const auto info = chart.property("pgn_network_chart_geometry").toJsonArray().at(0).toObject();
        auto band = info["rate_band"].toObject();
        QPointF pos(band["x"].toDouble() + band["width"].toDouble() - 1.,
                    band["y"].toDouble() + band["height"].toDouble() / 2.);
        QMouseEvent move(QEvent::MouseMove, pos, chart.mapToGlobal(pos.toPoint()),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&chart, &move);
        const auto hover = chart.property("pgn_network_chart_hover").toJsonObject();
        REQUIRE(hover["height"].toInt() == 3 && hover["block_height"].toInt() == 3);
        REQUIRE(hover["time"].toInteger() * 1000 == medianMs && hover["block_time"].toInteger() * 1000 == headerMs);
        const auto text = chart.property("pgn_network_chart_hover_text").toString();
        REQUIRE(text.contains("10 min to " + QLocale::c().toString(instant, "HH:mm:ss") + zone));
        REQUIRE(text.contains("UTC") == useUtc);
    }
    auto stale = std::make_shared<pgn::wallet::DifficultySeries>(*archive);
    stale->points[3].medianTime -= 10;
    stale->tipHash = QString(64, 'e');
    chart.setSnapshot(snapshot(3));
    chart.setBlockDifficulty(stale);
    REQUIRE(chart.tipTimeMs() == medianMs);
    chart.setSnapshot(data);
    std::cerr << "tip offset with a stale archive (ms) " << qRound64(chart.tipTimeMs()) - medianMs << '\n';
    REQUIRE(chart.tipTimeMs() == medianMs);
    REQUIRE(!chart.grab().isNull());
    REQUIRE(chart.property("pgn_rate_plot_bounds").toList().value(0).toDouble() == (origin + 600) * 1000);
    stale = std::make_shared<pgn::wallet::DifficultySeries>(*archive);
    stale->points.resize(3);
    stale->tipHash = QString(64, 'c');
    chart.setBlockDifficulty(stale);
    REQUIRE(chart.tipTimeMs() == medianMs);
    chart.setBlockDifficulty(archive);
    REQUIRE(chart.tipTimeMs() == headerMs);
    chart.setBlockDifficulty({});
    REQUIRE(chart.tipTimeMs() == medianMs);
    return 0;
}
"""


class NetworkChartTest(unittest.TestCase):
    def test_header_median_partial_archive_and_zone(self):
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            cpp = folder / 'c27.cpp'
            cpp.write_text(PROBE, encoding='utf-8')
            exe, env = build(cpp, folder, extra=[ROOT / "src/ui/network_series_chart.cpp"])
            subprocess.run([exe], cwd=d, env=env, check=True, timeout=30)
