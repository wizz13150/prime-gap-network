"""Exercise the actual chart, including hover and zoom, without a running client."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

import incident_native as native


PROBE = r"""
#include "ui/network_series_chart.h"
#include <QApplication>
#include <QJsonDocument>
#include <QJsonArray>
#include <QMouseEvent>
#include <QWheelEvent>
#include <iostream>
using pgn::ui::NetworkSeriesChart;

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    NetworkSeriesChart chart;
    chart.resize(1050, 320);
    chart.setSmoothed(true);
    chart.setProperty("pgn_network_chart_instant_zoom", true);
    QJsonObject result;
    auto measure = [&](QString key, int cadence, int seconds, int change, int gap, int half=3600) {
        QJsonArray points, power;
        const qint64 origin = 1793550000;
        for (int i = 0; i <= 2*half; i += cadence) {
            if (i > half - gap && i < half) continue;
            const int rate = i <= change ? 14 : 2;
            points.append(QJsonObject{{"time", origin+i}, {"height", i/cadence+1},
                {"merit_target_q16", 1802240}, {"window_seconds", seconds},
                {"reported_positions", QString::number(rate*seconds)}});
            power.append(QJsonObject{{"time", origin+i}, {"seconds", seconds}, {"rate", rate}});
        }
        chart.setSnapshot({{"points", points}, {"window_seconds", seconds}, {"span_seconds", 2*half}, {"power", power}});
        for (int zoom = 0; zoom < 2; ++zoom) {
            chart.grab();
            auto bounds = chart.property("pgn_rate_plot_bounds").toList();
            if (bounds.size() != 4) std::exit(2);
            auto area = chart.property("pgn_network_chart_geometry").toJsonArray()[0].toObject()["rate_band"].toObject();
            const QPointF at(area["x"].toDouble()+area["width"].toDouble()/2.,
                             area["y"].toDouble()+area["height"].toDouble()/2.);
            auto global = chart.mapToGlobal(at.toPoint());
            QMouseEvent mouse(QEvent::MouseMove, at, global, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(&chart, &mouse);
            chart.grab();
            QJsonObject hover = chart.property("pgn_network_chart_hover").toJsonObject();
            hover.insert("span", bounds[1].toDouble() - bounds[0].toDouble());
            result.insert(key + QString::number(zoom), hover);
            if (!zoom) {
                QWheelEvent wheel(at, global, {}, QPoint(0,120*84), Qt::NoButton,
                                  Qt::NoModifier, Qt::ScrollUpdate, false);
                QApplication::sendEvent(&chart, &wheel);
            }
        }
        chart.setSnapshot({});
    };
    measure("hour", 600, 600, 0, 0);
    measure("half", 600, 600, 1800, 0);
    measure("dense", 300, 600, 1800, 0);
    measure("gap", 600, 600, 1800, 1800);
    measure("weekly", 2372, 2372, 126*2372, 0, 127*2372);
    measure("weeklyGap", 2372, 2372, 125*2372, 4744, 127*2372);
    measure("partial", 30, 600, 270, 0, 300);
    std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).toStdString();
}
"""


class RollingHour(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'chart.cpp'
            path.write_text(PROBE, encoding='utf-8')
            exe, env = native.build(path, path.parent, [native.ROOT/'src/ui/network_series_chart.cpp'])
            cls.views = json.loads(subprocess.check_output([exe], cwd=d, env=env, timeout=30))

    def check_rate(self, key, expected, covered=3600, half=3600):
        before, after = [self.views[key + str(i)] for i in range(2)]
        self.assertLess(after['span'], before['span'])
        self.assertLessEqual(after['span'], 1001)
        for view in (before, after):
            self.assertEqual(view['time'], 1793550000 + half)
            self.assertEqual(view['visible_rate'], 2)
            self.assertAlmostEqual(view['smoothed_rate'], expected)
            self.assertEqual(view['average_seconds'], covered)

    def test_exact_hour_drops_old_peak_even_after_zoom(self):
        self.check_rate('hour', 2)

    def test_equal_durations_have_equal_weight_at_both_resolutions(self):
        self.check_rate('half', 8)
        self.check_rate('dense', 8)

    def test_gap_resets_the_average(self):
        self.check_rate('gap', 2, 600)
        self.check_rate('weeklyGap', 2, 2372, 127*2372)

    def test_weekly_grid_clips_the_oldest_measurement(self):
        self.check_rate('weekly', (14 * 1228 + 2 * 2372) / 3600, 3600, 127*2372)

    def test_partial_hour_counts_each_observed_second_once(self):
        self.check_rate('partial', (14 * 870 + 2 * 30) / 900, 900, 300)
