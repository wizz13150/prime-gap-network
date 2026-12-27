// Tab 01 with a card of this computer and two of another one: same instruments, their age, never an old value as present.
#include "ui/mining_canvas.h"
#include "ui/mining_control_binding.h"
#include "ui/render/remote_card.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QMouseEvent>
#include <QSettings>
#include <QTemporaryDir>

#include <cstdio>
#include <cstdlib>
#include <memory>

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
    app.setApplicationName("RemoteCards");
    QDir out(argc > 1 ? argv[1] : home.path());
    out.mkpath(".");
    const QString here = "GPU-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa", first = "GPU-bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb", second = "GPU-cccccccc-cccc-cccc-cccc-cccccccccccc";
    const auto device = [](const QString& id, const QString& name, double watts, double limit) {
        FrontierResourceDevice one;
        one.kind = "GPU"; one.deviceId = id; one.name = name;
        one.utilizationPercent = 98; one.memoryUtilizationPercent = 41; one.powerWatts = watts; one.powerLimitWatts = limit; one.temperatureC = 61;
        one.smClockMhz = 1500; one.memoryClockMhz = 5001; one.memoryUsedBytes = "9663676416"; one.memoryTotalBytes = "25769803776";
        return one;
    };
    const auto lane = [](const FrontierResourceDevice& device, bool on, bool draining = false) {
        FrontierTelemetrySnapshot one;
        one.authoritative = true; one.runId = "ticket-41"; one.gpuUuid = device.deviceId; one.gpuName = device.name; one.engineId = "gold";
        one.state = on ? "running" : "idle"; one.observedUtc = QDateTime::currentDateTimeUtc(); one.sequence = one.observedUtc.toMSecsSinceEpoch();
        one.gpuSmUtilPercent = on ? 98 : 0; one.gpuPowerWatts = device.powerWatts; one.gpuTemperatureC = device.temperatureC;
        one.domainStart = "149000000000000000000"; one.domainEnd = "149000500000000000000"; one.rowsTotal = "500000000000000"; one.rowsCompleted = "200000000000000";
        if (on) { one.e2ePositionsPerSecond = 1.18e12; one.powmPerSecond = 3.4e9; one.gapPairsTestedPerSecond = 5.8; }
        one.raw = {{"pgn_process_running", on}, {"pgn_device_enabled", on}, {"pgn_device_draining", draining}, {"pgn_device_drain_available", on && !draining}, {"legacy_miner_bound", on}};
        return one;
    };
    std::unique_ptr<QWidget> canvas(pgn::ui::createMiningCanvas());
    pgn::ui::configureMiningDashboard(canvas.get());
    canvas->setProperty("pgn_network_ticket_frame", QJsonObject{{"positions", "500000000000000"}});
    canvas->resize(1376, 170);
    const auto photo = [&](const char* name) { app.processEvents(); check(canvas->grab().save(out.filePath(QString(name) + ".png")), "picture"); };

    QStringList asked;
    int local = 0;
    bool slow = false; // the program has not answered yet
    pgn::ui::bindMiningResourceControls(canvas.get(), [&](const QString& id, const QString& request, bool on, int) {
        ++local;
        check(id == here, "a local click commands a local card");
        if (!slow || !on) pgn::ui::resolveDeviceControl(canvas.get(), id, request, true, on ? "on" : "off");
    });
    int drained = 0;
    pgn::ui::bindMiningDrain(canvas.get(), [&](const QString&) { return ++drained > 0; });
    pgn::ui::registerMiningSourceDevice(canvas.get(), here);
    pgn::ui::bindRemoteMiningControls(canvas.get(), [&](const QString& computer, const QString& card, const QString& request, bool on) {
        asked = {computer, card, request, on ? "start" : "stop"};
    });
    FrontierResourceTelemetrySnapshot sample;
    sample.valid = true;
    const auto mine = device(here, "NVIDIA GeForce RTX 4070", 180, 200);
    const auto measure = [&](bool on, bool draining = false) {
        sample.observedUtc = QDateTime::currentDateTimeUtc();
        sample.sequence = sample.observedUtc.toMSecsSinceEpoch();
        sample.devices = {mine};
        pgn::ui::presentResources(canvas.get(), sample);
        pgn::ui::presentDevice(canvas.get(), lane(mine, on, draining));
    };
    measure(true);
    canvas->show();
    photo("01-alone");
    const auto sent = pgn::ui::miningCardsOfThisComputer(canvas.get());
    check(sent.size() == 1 && sent[0].toObject()["id"] == here && sent[0].toObject()["mining"].toBool(), "this computer tells its own cards");

    const auto far1 = device(first, "NVIDIA GeForce RTX 3090", 301, 350), far2 = device(second, "NVIDIA GeForce RTX 3060", 88, 90);
    const auto remote = [&](bool on, bool draining, qint64 age, bool command = true) {
        pgn::ui::presentRemoteCards(canvas.get(), "wizz", "WIZZ", age, {
            QJsonObject{{"id", first}, {"name", "RTX 3090"}, {"command", command}, {"view", pgn::ui::remoteCardView(lane(far1, on, draining), far1)}},
            QJsonObject{{"id", second}, {"name", "RTX 3060"}, {"command", false}, {"view", pgn::ui::remoteCardView(lane(far2, true), far2)}}});
    };
    remote(true, false, 800);
    photo("02-with-wizz");
    // A card slowed by heat says so on its tile, here as from another computer; the mouse gets it in one sentence.
    auto hot = far1;
    hot.throttleClass = "THERMAL"; hot.throttleTelemetryAuthoritative = true; hot.temperatureC = 84; hot.smClockMhz = 1170;
    pgn::ui::presentRemoteCards(canvas.get(), "wizz", "WIZZ", 800, {
        QJsonObject{{"id", first}, {"name", "RTX 3090"}, {"command", true}, {"view", pgn::ui::remoteCardView(lane(hot, true), hot)}},
        QJsonObject{{"id", second}, {"name", "RTX 3060"}, {"command", false}, {"view", pgn::ui::remoteCardView(lane(far2, true), far2)}}});
    canvas->resize(1376, 420); app.processEvents();
    {
        const auto toggle = pgn::ui::miningToggleRect(canvas.get(), first);
        const QPointF at(toggle.left() - 60, toggle.bottom() + 9);
        QMouseEvent over(QEvent::MouseMove, at, canvas->mapToGlobal(at), Qt::NoButton, Qt::NoButton, {});
        QApplication::sendEvent(canvas.get(), &over);
    }
    photo("02b-slowed-by-heat");
    {
        QEvent away(QEvent::Leave);
        QApplication::sendEvent(canvas.get(), &away);
    }
    canvas->resize(1376, 170);
    remote(true, false, 800);
    check(pgn::ui::miningCardsOfThisComputer(canvas.get()).size() == 1, "cards of another computer are never told as ours");
    check(pgn::ui::remoteMiningCard(canvas.get(), "wizz", first) && !pgn::ui::remoteMiningCard(canvas.get(), "wizz", here), "who owns what");

    // An identifier has one owner: this computer first, then the first computer that showed it.
    pgn::ui::presentRemoteCards(canvas.get(), "clone", "CLONE", 100, {
        QJsonObject{{"id", here}, {"name", "RTX 4070"}, {"command", true}, {"view", pgn::ui::remoteCardView(lane(mine, false), mine)}},
        QJsonObject{{"id", first.toUpper()}, {"name", "RTX 3090"}, {"command", true}, {"view", pgn::ui::remoteCardView(lane(far1, false), far1)}}});
    check(!pgn::ui::remoteMiningCard(canvas.get(), "wizz", here), "no message takes the place of a card of this computer");
    pgn::ui::presentRemoteCards(canvas.get(), "clone", {}, 0, {});
    check(pgn::ui::remoteMiningCard(canvas.get(), "wizz", first), "nor of a card of another one");
    check(!pgn::ui::remoteMiningCard(canvas.get(), "clone", first), "the card of one computer is not the card of another");

    const auto click = [&](const QString& id) {
        const auto place = pgn::ui::miningToggleRect(canvas.get(), id);
        if (place.isEmpty()) return false;
        for (const auto kind : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(kind, place.center(), canvas->mapToGlobal(place.center()), Qt::LeftButton, kind == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {});
            QApplication::sendEvent(canvas.get(), &event);
        }
        app.processEvents();
        return true;
    };
    check(!click(second), "a card that may only be seen has no button");
    check(click(first) && asked.mid(0, 2) == QStringList{"wizz", first} && asked.last() == "stop" && !local, "the click is asked to the other computer, and only there");
    photo("03-asked");
    const auto once = asked;
    click(first);
    check(asked == once, "one order at a time");
    pgn::ui::resolveDeviceControl(canvas.get(), first, asked[2], true, "Stops after its ticket.");
    remote(true, true, 700);
    photo("04-last-ticket");
    click(first);
    check(asked == once, "a card that ends its ticket was already asked");
    remote(false, false, 700);
    photo("05-off");
    check(click(first) && asked.last() == "start", "start");
    pgn::ui::resolveDeviceControl(canvas.get(), first, asked[2], false, "The other computer cannot be reached. Nothing was asked.");
    photo("06-refused");
    remote(true, false, 65000);
    photo("07-old");
    check(pgn::ui::miningToggleRect(canvas.get(), first).isEmpty(), "nobody commands what they cannot see now");

    // An order received here: the doors of the clicks, and an answer each time.
    QString answer;
    const auto obey = [&](const QString& id, bool start) {
        answer = "none";
        pgn::ui::obeyMiningOrder(canvas.get(), id, start, "ALEX", [&](bool done, const QString& reason) { answer = (done ? "done: " : "no: ") + reason; });
        return answer;
    };
    measure(true);
    app.processEvents();
    check(obey(first, true).startsWith("no") && obey("GPU-x", true).startsWith("no"), "only a card of this computer");
    check(obey(here, true) == "done: Already mining." && !local, "already mining");
    check(obey(here, false).startsWith("done") && drained == 1 && !local, "stop is after the ticket, never at once");
    measure(true, true);
    app.processEvents();
    check(obey(here, true).startsWith("no") && !local, "not while it ends its ticket");
    photo("09-last-ticket-asked");
    measure(false);
    app.processEvents();
    check(obey(here, false) == "done: Already stopped.", "already stopped");
    photo("10-stopped-by");
    const auto notice = [&] { app.processEvents(); return canvas->grab(QRect(276, 34, 210, 13)).toImage(); };
    const auto said = notice();
    measure(true);
    notice();
    measure(false);
    check(notice() != said, "a stop decided here later is not said to be the other computer's");
    check(obey(here, true).startsWith("done") && local == 1, "start goes through the local door");

    // Its program starts, or waits to start again: nothing is computed yet, and the order counts all the same.
    const auto starting = [&](bool waiting) {
        measure(false);
        app.processEvents();
        pgn::ui::bindMinerIntent(canvas.get(), [=](const QString&) { return waiting ? pgn::ui::MinerIntent::WaitsToStart : pgn::ui::MinerIntent::On; });
    };
    starting(false);
    check(obey(here, true) == "done: Already mining." && local == 1, "a program that starts is not started again");
    check(obey(here, false).startsWith("done: Stops") && drained == 2 && local == 1, "a program that starts stops too");
    starting(true);
    check(obey(here, true) == "done: Already waiting to start." && local == 1, "a start asked meanwhile changes nothing");
    check(obey(here, false) == "done: off" && drained == 2 && local == 2, "a stop ends the wait before the next start");
    pgn::ui::bindMinerIntent(canvas.get(), {});
    measure(false);
    app.processEvents();
    slow = true;
    check(obey(here, true) == "none" && local == 3, "a start without work is answered later");
    check(obey(here, true).startsWith("no: This card is changing") && local == 3, "it is not started twice");
    pgn::ui::bindMinerIntent(canvas.get(), [](const QString&) { return pgn::ui::MinerIntent::On; });
    check(obey(here, false) == "done: Stops after its ticket." && drained == 3 && local == 3, "a miner that starts may hold a ticket: never stopped at once");
    check(obey(here, false) == "done: Stops after its ticket." && drained == 3 && local == 3, "asked once");
    slow = false;

    // The inventory of this computer stops: its last numbers are not told as present ones.
    const auto told = [&] { return pgn::ui::miningCardsOfThisComputer(canvas.get())[0].toObject()["view"].toObject(); };
    measure(true);
    check(told()["watts"].toDouble() == 180, "what is measured is told");
    sample.stale = true;
    sample.sequence += 1;
    pgn::ui::presentResources(canvas.get(), sample);
    check(!told().contains("watts") && !told().contains("celsius") && told()["pgn_device_enabled"].toBool(), "what is not measured any more is not");

    pgn::ui::presentRemoteCards(canvas.get(), "wizz", {}, 0, {});
    photo("08-removed");
    check(!pgn::ui::remoteMiningCard(canvas.get(), "wizz", first), "a removed computer leaves nothing");

    // What another computer writes never enters elsewhere than in the known fields.
    const auto odd = pgn::ui::readRemoteCard(first, "X\n<b>", {{"watts", -4}, {"celsius", "hot"}, {"done", "12a"}, {"run", QString(500, 'r')}, {"secret", 1}}, 1);
    check(!odd.device.powerWatts && !odd.device.temperatureC && odd.lane.rowsCompleted.isEmpty() && odd.lane.runId.size() == 80 && !odd.lane.raw.contains("secret") && !odd.device.name.contains('\n'), "only known, plain values");
    std::puts("PASS remote-cards-view");
}
