#include "app/home_feed.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using pgn::app::HomeFeed;
using namespace pgn::ui;

void check(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

QJsonObject payment(const QString& id, const QDateTime& date, int confirmations)
{
    return {{"txid",id},{"category","receive"},{"confirmations",confirmations},
        {"time",date.toSecsSinceEpoch()},{"_pgn_atomic",QJsonObject{{"amount","1250000000"}}}};
}

QJsonObject audit(qint64 height, const QString& id)
{
    const QJsonObject job{{"slot",0},{"attempt",1},{"state","passed"},{"passed_height",height}};
    const QJsonObject row{{"request_id",id},{"jobs",QJsonArray{job}}};
    return {{"state",QJsonObject{{"height",height}}},{"audits",QJsonArray{row}}};
}
}

int main(int argc, char** argv)
try {
    QCoreApplication app(argc, argv);
    check(argc == 2, "Network index fixture path missing");
    QFile file(QString::fromLocal8Bit(argv[1]));
    check(file.open(QIODevice::ReadOnly), "Network index fixture unavailable");
    const auto index = QJsonDocument::fromJson(file.readAll()).object().value("busy").toObject();
    const auto now = QDateTime::fromString("2026-12-25T13:00:00Z", Qt::ISODate);
    const QString a(64, 'a'), b(64, 'b'), c(64, 'c');
    const QJsonObject balance{{"_pgn_atomic",QJsonObject{{"trusted","1148260000000"},{"immature","102600000000"}}}};
    const QJsonArray initialPayments{payment(a, now.addSecs(-600), 1)};
    const auto hydrate = [&](HomeFeed& feed) {
        feed.head(a, 874, now, now.addSecs(-30), 8, "UP TO DATE");
        feed.networkIndex(index);
        feed.wallet(balance, initialPayments, true, "tPGN", false, false, now);
        feed.auditActivity(audit(874, a));
        feed.deliveries(QJsonArray{QJsonObject{{"request_id",a},{"confirmed",true}}});
    };

    HomeFeed feed;
    feed.show(true, false);
    hydrate(feed);
    auto reading = feed.take(now);
    check(reading.events.empty(), "Hydration animated historical facts");
    check(reading.state.node.height == 874 && reading.state.node.peers == 8 && reading.state.node.lightServed == 9 &&
          reading.state.node.blockAgeSeconds == 30, "Confirmed head mapping");
    check(reading.state.wallet.balance == 1148260000000LL &&
          reading.state.wallet.payments && reading.state.wallet.payments->size() == 1, "Exact wallet mapping");
    check(!reading.state.node.blocksVerified && !reading.state.node.proofsChecked &&
          !reading.state.wallet.history && !reading.state.wallet.todayChange && !reading.state.notice, "Unknown values were filled");
    hydrate(feed);
    check(feed.take(now).events.empty(), "An identical re-read replayed");

    QObject rail;
    int progressChanges = 0;
    feed.watch(&rail, {"progress"}, [&] { ++progressChanges; });
    feed.watch(&rail, {"deliveries"}, [&] { feed.deliveries(rail.property("deliveries").toJsonArray()); });
    feed.head(b, 875, now, now, 7, "UP TO DATE");
    feed.auditActivity(audit(875, b));
    rail.setProperty("progress", 0.68);
    rail.setProperty("deliveries", QJsonArray{QJsonObject{{"request_id",b},{"confirmed",true}}});
    feed.wallet(balance, QJsonArray{payment(b, now, 0), initialPayments.first()}, true, "tPGN", false, false, now);
    reading = feed.take(now);
    check(progressChanges == 1 && reading.state.node.peers == 7 && reading.events.size() == 3,
          "Live block, audit and ticket transition");
    check(reading.events[0].kind == HomeKind::Block && reading.events[1].kind == HomeKind::Audit &&
          reading.events[2].kind == HomeKind::VerifiedWork, "Events do not match their source");
    check(reading.events[0].serial < reading.events[1].serial &&
          reading.events[1].serial < reading.events[2].serial, "Event serials did not increase");
    feed.wallet(balance, QJsonArray{payment(b, now, 1), initialPayments.first()}, true, "tPGN", false, false, now);
    reading = feed.take(now);
    check(reading.events.size() == 1 && reading.events[0].kind == HomeKind::Payment, "Confirmation must produce one payment event");
    feed.wallet(balance, initialPayments, true, "tPGN", true, false, now);
    reading = feed.take(now);
    check(reading.state.wallet.amountsHidden && !reading.state.wallet.balance && !reading.state.wallet.payments, "Privacy leaked");

    const QJsonArray rows{QJsonArray{now.toSecsSinceEpoch(),7},
        QJsonArray{now.addDays(-1).toSecsSinceEpoch(),5},
        QJsonArray{now.addDays(-2).toSecsSinceEpoch(),3}};
    feed.tickets(b, HomeFeed::ticketHistory(rows));
    check(feed.take(now).state.totals.ranges == 7, "Today period");
    feed.setPeriod(HomePeriod::Yesterday);
    check(feed.take(now).state.totals.ranges == 5, "Yesterday period");
    feed.setPeriod(HomePeriod::AllTime);
    check(feed.take(now).state.totals.ranges == 15, "All time period");
    feed.tickets(b, HomeFeed::ticketHistory(QJsonArray{QJsonArray{now.toSecsSinceEpoch()}}));
    check(!feed.take(now).state.totals.ranges, "A partial reading was published");
    feed.tickets(b, HomeFeed::ticketHistory(rows));

    int publications = 0;
    feed.present = [&] { ++publications; };
    feed.show(false, false);
    feed.head(c, 876, now.addSecs(10), now, 9, "UP TO DATE");
    QCoreApplication::processEvents();
    check(publications == 0, "Hidden Home projected a reading");
    feed.show(true, false);
    check(feed.take(now).events.empty() && !feed.take(now).state.settledTickets, "A hidden event or an old branch replayed");
    HomeFeed reopened;
    reopened.show(true, false);
    hydrate(reopened);
    check(reopened.take(now).events.empty(), "Restart replayed the initial snapshots");

    qint64 total = 0;
    constexpr int repetitions = 2000;
    std::array<qint64, repetitions> durations{};
    const QJsonObject frame{{"phase","Searching"},{"ticket_id",a},{"request_id",a},{"ticket_number",5253}};
    const QJsonObject hardware{{"devices",QJsonArray{QJsonObject{{"name","Example GPU"}}}}};
    const QJsonObject best{{"ticket_id",a},{"rows",QJsonArray{QJsonObject{{"gap",1016}}}}};
    for (int i = 0; i < repetitions; ++i) {
        QElapsedTimer clock;
        clock.start();
        reopened.mining(frame, true, hardware, 0.68, 471, best);
        const auto snapshot = reopened.take(now);
        const auto duration = clock.nsecsElapsed();
        durations[i] = duration;
        total += duration;
        check(snapshot.state.node.height == 874 && snapshot.state.mining.active == true &&
              snapshot.state.mining.firstAudit == "Counts match" && snapshot.state.mining.bestGap == 1016,
              "State changed during the timed run");
    }
    std::sort(durations.begin(), durations.end());
    const auto p99 = durations[repetitions * 99 / 100 - 1];
    std::cout << "HomeFeed GUI-thread assembly, mean " << double(total) / repetitions / 1000
              << " us, p99 " << double(p99) / 1000 << " us, max " << double(durations.back()) / 1000
              << " us, " << repetitions << " reads\n";
    check(p99 < 2000000, "Home feed assembly exceeded 2 ms at p99");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
