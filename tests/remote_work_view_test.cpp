// Tab 01 on a computer without a card: the cards of another computer of the same person, and the ticket of the chosen
// one in the rail and the tables. Two cards of one computer: each goes on where it was, and all time counts both.
#include "gallery/mining_rail_fixture.h"
#include "ui/mining_canvas.h"
#include "ui/render/remote_card.h"
#include "ui/render/remote_work.h"

#include <QApplication>
#include <QDir>
#include <QJsonDocument>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>

#include <cstdio>
#include <cstdlib>

using namespace gallery::fixtures;

static void check(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL %s\n", what); std::exit(1); }
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QTemporaryDir home;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    app.setOrganizationName("Isolated");
    app.setApplicationName("RemoteWork");
    QDir out(argc > 1 ? argv[1] : home.path());
    out.mkpath(".");
    const QString first = "GPU-bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb", second = "GPU-cccccccc-cccc-cccc-cccc-cccccccccccc";

    QWidget page;
    page.setStyleSheet("background:#03141b;");
    page.resize(1376, 860);
    auto* box = new QVBoxLayout(&page);
    auto* canvas = pgn::ui::createMiningCanvas(&page);
    pgn::ui::configureMiningDashboard(canvas);
    canvas->setFixedHeight(330);
    box->addWidget(canvas);
    const auto tab = miningRail(page, canvas, *box, home.path());
    QJsonObject shown;
    tab.rail->onWorkSelected = [&](const QJsonObject& frame) { shown = frame; pgn::ui::presentMiningTicketData(tab.results, frame); };
    tab.rail->onWorkBeside = [&](const QJsonObject& frame) { pgn::ui::observeMiningTicketData(tab.results, frame); };
    page.show();
    const auto photo = [&](const char* name) { app.processEvents(); check(page.grab().save(out.filePath(QString(name) + ".png")), "picture"); };

    // What leaves: what is drawn, and nothing else of the other computer.
    auto frame = railPacket(railBest(), railBest(), 700);
    frame.insert("stream_id", "s1");
    frame.insert("local_sequence", 1);
    frame.insert("ticket_number", "4127");
    frame.insert("report_root", "C:/Users/somebody/data");
    frame.insert("message", "<img src=x>\x01 Mining");
    auto scopes = frame["scopes"].toObject();
    frame.insert("scopes", scopes);
    const auto totals = [](const char* ranges, const char* found) {
        QJsonObject sizes;
        for (int gap = 954; gap < 1600; gap += 2) sizes.insert(QString::number(gap), QString::number(1600 - gap));
        return QJsonObject{{"completed_tickets", ranges}, {"ticket_count", ranges}, {"positions", "90000000000000"}, {"tests", "4100000000000"},
            {"active_time_ns", "7260000000000"}, {"completed_timed_tickets", ranges}, {"completed_compute_time_ns", "7000000000000"}, {"best", railBest()},
            {"clock_epoch", "private"}, {"statistics", QJsonObject{{"count_total", found}, {"at_or_above_target", "3"}, {"threshold_counts", sizes},
                {"merit_band_counts", QJsonObject{{"25", 60}, {"26", 12}, {"27", 5}, {"28", 3}}}}}};
    };
    const auto sent = pgn::ui::remoteWork(frame, {{"session", totals("41", "80")}, {"history", totals("4100", "8000")}});
    check(!sent.contains("report_root") && !sent.contains("source_device") && !sent["scopes"]["session"].toObject().contains("clock_epoch"), "only what is drawn leaves");
    check(sent["message"] == "img src=x Mining", "plain words");
    check(sent["scopes"].toObject()["ticket"].toObject()["best"].toArray().size() == 15, "fifteen rows");
    const auto size = QJsonDocument(sent).toJson(QJsonDocument::Compact).size();
    std::printf("%lld bytes for a ticket\n", static_cast<long long>(size));
    check(size < 20000, "small");
    check(sent["scopes"]["history"]["statistics"]["threshold_counts"].toObject().size() == 323 && sent["scopes"]["history"]["best"].toArray().size() == 1, "its whole history, its largest gap");
    std::printf("%lld bytes once packed for four cards\n", static_cast<long long>(qCompress(QJsonDocument(QJsonArray{sent, sent, sent, sent}).toJson(QJsonDocument::Compact), 6).size()));
    check(pgn::ui::readRemoteWork(first, "WIZZ", {}, true).isEmpty(), "no ticket, no line");

    const auto lane = [](const QString& id, const char* name, double watts) {
        FrontierResourceDevice device;
        device.kind = "GPU"; device.deviceId = id; device.name = name; device.utilizationPercent = 98; device.powerWatts = watts; device.temperatureC = 61;
        FrontierTelemetrySnapshot one;
        one.authoritative = true; one.runId = railTicket; one.gpuUuid = id; one.state = "running"; one.e2ePositionsPerSecond = 1.18e12; one.powmPerSecond = 3.4e9;
        one.raw = {{"pgn_process_running", true}, {"pgn_device_enabled", true}};
        return pgn::ui::remoteCardView(one, device);
    };
    pgn::ui::presentRemoteCards(canvas, "wizz", "WIZZ", 800, {
        QJsonObject{{"id", first}, {"name", "RTX 3090"}, {"command", true}, {"view", lane(first, "RTX 3090", 301)}},
        QJsonObject{{"id", second}, {"name", "RTX 3060"}, {"command", true}, {"view", lane(second, "RTX 3060", 88)}}});
    const auto tell = [&](const QString& id, const char* name, const char* stream, int number, int sequence, int positions, bool fresh = true) {
        auto work = sent;
        work.insert("stream_id", stream);
        work.insert("ticket_id", QString(64, QChar('0' + number % 10)));
        work.insert("title", QString("Ticket %1").arg(4000 + number));
        work.insert("ticket_number", QString::number(4000 + number));
        work.insert("local_sequence", sequence);
        work.insert("positions", QString::number(positions));
        const auto read = pgn::ui::readRemoteWork(id, name, work, fresh);
        check(!read.isEmpty() && read["source_device"] == id, "read back");
        tab.rail->present(read);
    };
    tab.rail->setOwnCard(false);
    // What ALEX says of itself, without an NVIDIA card, never covers the ticket of the other computer.
    canvas->setProperty("pgn_local_runtime_stage", "miner_failed");
    canvas->setProperty("pgn_local_runtime_status", "No NVIDIA GPU was found on this computer");
    tell(first, "WIZZ · RTX 3090", "a", 1, 1, 700);
    check(tab.rail->selectWorkSource(first), "alone");
    photo("00-alone");
    check(tab.rail->property("pgn_ticket_work_presentation").toJsonObject()["title"].toString().startsWith("WIZZ · RTX 3090 · ")
          && !tab.rail->property("pgn_ticket_work_presentation").toJsonObject()["problem"].toBool(), "its name and its own state");
    tell(second, "WIZZ · RTX 3060", "b", 2, 1, 300);
    check(tab.rail->selectWorkSource(first) && shown["ticket_number"] == "4001", "the ticket of the chosen card");
    pgn::ui::selectMiningCard(canvas, first);
    const auto* best = tab.results->findChild<QTableWidget*>("pgn-results-best");
    photo("01-first");
    check(tab.rail->property("pgn_ticket_concurrent_work").toJsonArray().size() == 1, "one line beside: the other card, none for a card this computer does not have");
    check(!best || !best->item(0, 0)->text().isEmpty(), "its gaps");
    check(tab.rail->selectWorkSource(second) && shown["ticket_number"] == "4002", "the other card");
    pgn::ui::selectMiningCard(canvas, second);
    photo("02-second");
    tell(first, "WIZZ · RTX 3090", "a", 1, 2, 900);
    check(tab.rail->selectWorkSource(first) && shown["positions"] == "900", "back on the first, where it is now");
    tell(first, "WIZZ · RTX 3090", "a", 1, 3, 950);
    check(shown["positions"] == "950", "and it goes on");
    tell(first, "WIZZ · RTX 3090", "a", 1, 3, 950, false);
    pgn::ui::selectMiningCard(canvas, first);
    photo("03-last-reported");
    check(tab.rail->property("pgn_ticket_display_phase") == "Last reported" && !tab.rail->property("pgn_ticket_cycle_eta_seconds").isValid(), "an old ticket is said as such, with no time left");
    tab.rail->forgetWorkSource(first);
    tab.rail->forgetWorkSource(second);
    pgn::ui::presentRemoteCards(canvas, "wizz", {}, 0, {});
    photo("04-gone");
    check(tab.rail->workSource() == "GPU" && tab.rail->workSources() == QStringList{"GPU"}, "a removed computer leaves nothing");
    std::puts("PASS remote-work-view");
}
