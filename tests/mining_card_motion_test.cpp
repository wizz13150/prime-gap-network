// 14A and 15A on the real canvas of tab 01, with simulated cards: nothing mines here.
#include "motion_bench.h"
#include "booking/booking_model.h"
#include "ui/mining_canvas.h"
#include "ui/render/telemetry.h"
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <memory>

using namespace bench;
using pgn::ui::motion::Motion;
int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new Quiet);
    QTemporaryDir home;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    pgn::booking::BookingModel booking(home.filePath("booking.sqlite"));
    QWidget page;
    page.setStyleSheet("background:#02131a");
    auto* box = new QVBoxLayout(&page);
    box->setContentsMargins(0, 0, 0, 0);
    auto* canvas = pgn::ui::createMiningCanvas(&page);
    box->addWidget(canvas);
    pgn::ui::bindBookingModel(canvas, &booking);
    pgn::ui::configureMiningDashboard(canvas);
    canvas->setProperty("pgn_card_geometry_enabled", true);
    canvas->setProperty("pgn_network_ticket_frame", QJsonObject{{"positions", "200000000000000"}});
    page.resize(980, 150);
    qint64 clock = 0;
    const auto card = [&](std::optional<double> scale) {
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
    };
    card(1.);
    page.show();
    pass(80);
    Paints paints(canvas);  // the canvas keeps its own beat, eight whole paintings a second
    pass(1000);
    check(paints.count == 0 && paints.whole <= 9, QString("at rest the cards were painted %1 + %2 times").arg(paints.count).arg(paints.whole));
    const auto calmBefore = shot(canvas, true);

    // A new measurement: the arc slides, and only its square is painted.
    card(.55);
    pass(20);
    paints.reset();
    pass(120);
    const auto area = canvas->width() * canvas->height();
    int painted = 0;
    for (const auto& r : paints.last) painted += r.width() * r.height();
    check(paints.count >= 3 && painted < area / 5, QString("the arcs did not slide alone: %1 paintings, %2 of %3 pixels").arg(paints.count).arg(painted).arg(area));
    shot(canvas, true);
    pass(400);
    std::cout << "14A one image of the arcs " << paints.mean() << " ms (worst " << paints.worst / 1e6 << "), all the cards "
              << canvas->property("pgn_paint_ns").toLongLong() / 1e6 << " ms" << std::endl;
    const auto after = shot(canvas, true);
    paints.reset();
    pass(1000);
    check(paints.count == 0 && paints.whole <= 9, QString("painted %1 + %2 times after the end").arg(paints.count).arg(paints.whole));
    check(after != calmBefore, "the new measurement is not shown");

    // The end of the movement and a plain painting are the same image, to the pixel.
    canvas->update();
    pass(30);
    check(shot(canvas) == after, "the slide left something behind");
    Quiet::on = true;
    card(.8);
    const auto direct = shot(canvas);
    paints.reset();
    pass(400);
    check(paints.count == 0 && paints.whole <= 5 && shot(canvas) == direct, "it moved although animations are off");
    Quiet::on = false;
    card(.8);  // the same measurement again
    pass(30);
    paints.reset();
    pass(300);
    check(paints.count == 0, "the same measurement moved an arc");

    sheet("14A");
    // 15A: a real start, step after step.
    card({});
    pass(400);
    const auto step = [&](int done, const char* running) {
        canvas->setProperty("pgn_mining_startup_step", QString::fromUtf8(running));
        canvas->setProperty("pgn_mining_startup_sides", QPoint(done, 4));
        canvas->update();
    };
    canvas->setProperty("pgn_mining_startup_sides", QPoint());
    pass(30);
    step(0, "CORE · GATEWAY"); pass(60); shot(canvas, true);
    step(1, "NETWORK"); pass(400);
    step(2, "TICKET"); pass(150); shot(canvas, true); pass(300);
    step(3, "GPU"); pass(400);
    paints.reset();
    pass(300);
    check(paints.count == 0 && paints.whole <= 4, "the outline goes on moving between two steps");
    card(1.);
    step(4, "");
    pass(20);
    paints.reset();
    pass(430); shot(canvas, true);
    pass(1300);
    std::cout << "15A " << paints.whole << " whole paintings of " << canvas->property("pgn_paint_ns").toLongLong() / 1e6 << " ms, " << paints.count
              << " of the arcs, " << paints.mean() << " ms" << std::endl;
    paints.reset();
    pass(1000);
    check(paints.count == 0 && paints.whole <= 9, QString("painted %1 + %2 times after the start").arg(paints.count).arg(paints.whole));
    const auto running = shot(canvas, true);
    sheet("15A");
    canvas->setProperty("pgn_mining_startup_sides", QPoint());  // a next ticket: no start
    canvas->update(); pass(60);
    canvas->setProperty("pgn_mining_startup_sides", QPoint(4, 4));
    canvas->update(); pass(20);
    paints.reset();
    pass(400);
    check(paints.count == 0 && paints.whole <= 5 && shot(canvas) == running, "a next ticket looked like a start");
    std::cout << (failed ? "FAILED" : "PASS") << " mining card motion" << std::endl;
    return failed ? 1 : 0;
}
