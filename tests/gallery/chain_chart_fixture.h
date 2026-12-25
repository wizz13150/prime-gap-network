#pragma once

#include "ui/network_series_chart.h"
#include <QJsonArray>
#include <QJsonObject>
#include <cmath>

namespace gallery {

struct ChartReadings {
    static constexpr qint64 start = 1797473400;
    int blocks = 60;
    qint64 later = 0;  // the newest power, a few seconds after the last block
    QJsonObject snapshot() const
    {
        QJsonArray points, power;
        for (int h = 1; h <= blocks; ++h) {
            const auto time = start + 1200 * h;
            points.append(QJsonObject{{"time", time}, {"height", h}, {"hash", QString(64, QChar('a' + h % 6))}, {"gold_count", 1},
                {"merit_target_q16", qint64((27.5 + .3 * std::sin(h * .4)) * 65536)}, {"window_seconds", 600}, {"reported_positions", "1000"}, {"audited_positions", "0"}});
            power.append(QJsonObject{{"time", time}, {"seconds", 1200}, {"rate", 6e12 + 2e12 * std::sin(h * .55)}});
        }
        if (later) power.append(QJsonObject{{"time", start + 1200 * blocks + later}, {"seconds", 1200}, {"rate", 6e12}});
        return QJsonObject{{"schema", "PGN_NETWORK_METRICS_V1"}, {"height", blocks}, {"points", points}, {"power", power}, {"span_seconds", 86400}};
    }
    auto series() const
    {
        auto out = std::make_shared<pgn::wallet::DifficultySeries>();
        out->complete = true;
        out->points.resize(std::size_t(blocks) + 1);
        for (int h = 1; h <= blocks; ++h) {
            auto& point = out->points[std::size_t(h)];
            point.value = 27.5 + .3 * std::sin(h * .4);
            point.time = start + 1200 * h;
            point.medianTime = point.time;
        }
        return out;
    }

    void read(pgn::ui::NetworkSeriesChart& chart) const
    {
        chart.setSnapshot(snapshot());
        chart.setBlockDifficulty(series());
    }
};

}  // namespace gallery
