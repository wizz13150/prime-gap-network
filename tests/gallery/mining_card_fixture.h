#pragma once

#include "booking/booking_model.h"
#include "ui/mining_canvas.h"
#include "ui/render/telemetry.h"

#include <QJsonObject>
#include <QVBoxLayout>
#include <optional>

namespace gallery::fixtures {

inline QWidget* miningCanvas(QWidget& page, QVBoxLayout& box, pgn::booking::BookingModel& booking)
{
    auto* canvas = pgn::ui::createMiningCanvas(&page);
    box.addWidget(canvas);
    pgn::ui::bindBookingModel(canvas, &booking);
    pgn::ui::configureMiningDashboard(canvas);
    canvas->setProperty("pgn_card_geometry_enabled", true);
    canvas->setProperty("pgn_network_ticket_frame", QJsonObject{{"positions", "200000000000000"}});
    return canvas;
}

inline void cardMeasurement(QWidget* canvas, qint64& clock, std::optional<double> scale)
{
    ++clock;
    FrontierTelemetrySnapshot lane;
    lane.authoritative = true; lane.runId = "fixture"; lane.gpuUuid = "GPU-fixture"; lane.gpuName = "RTX 3090 (simulated)";
    lane.engineId = "motion-test"; lane.observedUtc = QDateTime::currentDateTimeUtc(); lane.rowsCompleted = "400";
    lane.gpuSmUtilPercent = scale ? 97. : 0.;
    lane.raw = {{"pgn_process_running", scale.has_value()}, {"pgn_source_interval_ns", "1000000000"},
                {"pgn_source_time_ns", QString::number(clock * 1000000000)}, {"pgn_clock_namespace", "motion-test"}};
    if (scale) {
        lane.state = "running"; lane.e2ePositionsPerSecond = 1.2e12 * *scale; lane.powmPerSecond = 3.4e9 * *scale;
        lane.raw["legacy_estimated_pps"] = 1.2e12 * *scale; lane.raw["pgn_processed_gaps_per_second"] = 5.8 * *scale;
    } else lane.state = "idle";
    pgn::ui::presentDevice(canvas, lane);
}

inline void startupStep(QWidget* canvas, int done, const char* running)
{
    canvas->setProperty("pgn_mining_startup_step", QString::fromUtf8(running));
    canvas->setProperty("pgn_mining_startup_sides", QPoint(done, 4));
    canvas->update();
}

}  // namespace gallery::fixtures
