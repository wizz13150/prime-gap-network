// What mining brought, day after day: read from the file the Explorer writes, made here by the Explorer's own code.
// Usage: pgn-wallet-earnings-walk [folder for the pictures]
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "ui/wallet_history_tools.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <QMainWindow>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
using namespace human;
using namespace pgn::ui;

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir home;
    qputenv("PGN_HORIZON_HOME", home.path().toUtf8());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    QApplication app(argc, argv);
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    if (argc > 1) { folder = QString::fromLocal8Bit(argv[1]); QDir().mkpath(folder); }
    const auto mine = address(60), other = address(61), genesis = QString(64, 'a');
    const auto scriptOf = [](const QString& of) { return pgn::wallet::checkAddress(of, true).script; };
    constexpr qint64 coin = 10000000000LL;
    const auto noon = QDateTime(QDate::currentDate(), QTime(0, 1));
    rewards::RewardStore store;
    int height = 0;
    const auto pay = [&](const QDateTime& at, rewards::Kind kind, qint64 coins, const QString& to) {
        rewards::BlockRewards block;
        block.height = ++height;
        block.hash = QString::number(height, 16).rightJustified(64, '0');
        block.time = at.toSecsSinceEpoch();
        block.gold = kind == rewards::Kind::Gold;
        rewards::Award award;
        award.height = height;
        award.block = block.hash;
        award.time = block.time;
        award.kind = kind;
        award.coin = coins;
        award.owner = scriptOf(to);
        award.request = QString::number(height);
        block.awards.append(award);
        if (!store.add(block, 1, {})) throw std::runtime_error("the store refused a block");
    };
    QMainWindow window;
    const auto text = [&](const char* name) { return visible(window, name) ? see<QLabel>(window, name)->text() : QString(); };
    const auto report = [](const char* walk) { std::cout << "WALK " << walk << ": " << std::exchange(clicks, 0) << " clicks, " << std::exchange(keys, 0) << " keys\n"; };
    try {
        // The bars alone.
        pgn::wallet::Earnings all;
        const QDate day(2026, 3, 4); // a Wednesday
        for (int back : {40, 9, 2, 0}) all.hours.append({day.addDays(-back).startOfDay().toSecsSinceEpoch() + 3600, {coin, 0, 0}, {1, 0, 0}});
        using pgn::wallet::EarnedStep;
        const auto weeks = pgn::wallet::earnedBars(all, EarnedStep::Week, 3, day);
        need(weeks.size() == 3 && weeks[2].from == QDate(2026, 3, 2) && weeks[2].sum.total() == 2 * coin && weeks[1].sum.total() == coin && !weeks[0].sum.total(), "weeks start on Monday, and an empty one stays");
        const auto months = pgn::wallet::earnedBars(all, EarnedStep::Month, 3, day);
        need(months[2].from == QDate(2026, 3, 1) && months[1].from == QDate(2026, 2, 1) && months[1].to == QDate(2026, 2, 28) && months[1].sum.total() == coin && months[0].sum.total() == coin, "months have their own lengths");
        const auto part = pgn::wallet::earnedBars(all, EarnedStep::Month, QDate(2026, 1, 20), QDate(2026, 3, 2));
        need(part.size() == 3 && part[0].from == QDate(2026, 1, 20) && part[0].to == QDate(2026, 1, 31) && part[2].to == QDate(2026, 3, 2) && part[0].sum.total() == coin && part[2].sum.total() == coin, "dates of one's own cut the first and the last bar");
        need(pgn::wallet::earnedBars(all, EarnedStep::Day, day.addDays(-364), day).size() == 365 && pgn::wallet::earnedBars(all, EarnedStep::Day, day, day.addDays(-1)).isEmpty(), "a year is 365 days");
        need(pgn::wallet::earnedSince(all, day.addDays(-6)).total() == 2 * coin && pgn::wallet::earnedSince(all, {}).total() == 4 * coin, "the sums");

        FakeCore core;
        core.addresses = {QJsonObject{{"address", mine}, {"label", "Mining"}, {"amount", 0}, {"txids", QJsonArray{"x"}}}};
        core.entries = {FakeCore::entry("immature", 17 * coin, mine, noon.toSecsSinceEpoch(), 3, QString(64, '1')), FakeCore::entry("generate", 17 * coin, mine, noon.addDays(-3).toSecsSinceEpoch(), 400, QString(64, '2'))};
        NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
        auto* panel = new WalletAccountPanel(core.request(), [] { return true; }, &hub, true, false, nullptr);
        const auto file = home.path() + "/" + genesis.left(16) + "-rewards.sqlite";
        panel->earnings()->source = [&] { return std::pair(file, genesis); };
        window.setCentralWidget(panel);
        window.resize(1440, 740);
        window.show();
        window.activateWindow();
        const auto read = [&] { core.tip += "+"; panel->refreshWallet(); settle(60); until([&] { return !panel->earnings()->reading(); }, 3000, "the file is read"); settle(30); };
        // 1. The first time: the Explorer has read nothing yet.
        read();
        tab(window, "Earnings");
        need(text("pgn-wallet-earnings-hint").contains("Explorer reads the blocks first") && text("pgn-wallet-earned-today") == QString(QChar(0x2014)), "nothing is guessed before the blocks are read");
        picture(window, "earnings-not-yet");
        need(store.open(home.path(), genesis, "policy"), "the Explorer opens its file");
        pay(noon.addDays(-50), rewards::Kind::Gold, 9 * coin, other);
        read();
        need(text("pgn-wallet-earnings-hint").contains("No mining reward yet") && !visible(window, "pgn-wallet-earnings-chart"), "somebody else's rewards are not mine");
        // 2. Every day.
        for (int back = 45; back > 0; --back) if (back % 5) {
            pay(noon.addDays(-back), rewards::Kind::Gold, (10 + back % 7) * coin, mine);
            pay(noon.addDays(-back).addSecs(4000), rewards::Kind::Silver, (3 + back % 3) * coin, mine);
            pay(noon.addDays(-back).addSecs(9000), rewards::Kind::Audit, coin, mine);
        }
        read();
        need(text("pgn-wallet-earned-today") == "0" && visible(window, "pgn-wallet-earnings-chart"), "a day without a reward is zero");
        need(text("pgn-wallet-earned-share-golds").contains("%") && text("pgn-wallet-earned-share-audits").contains("Audit pay"), "the shares are told");
        picture(window, "earnings-days");
        auto* chart = see<EarningsChart>(window, "pgn-wallet-earnings-chart");
        const int still = chart->frames();
        settle(300);
        need(chart->frames() == still && !chart->animating(), "nothing is drawn while nothing changes");
        pay(noon, rewards::Kind::Gold, 17 * coin, mine);
        core.tip += "+";
        panel->refreshWallet();
        until([&] { return chart->animating(); }, 3000, "a new reward makes its bar grow");
        until([&] { return !chart->animating(); }, 3000, "and the bar is still again");
        need(text("pgn-wallet-earned-today") == "17", "today's sum has it");
        picture(window, "earnings-new-reward");
        click(window, "pgn-wallet-earned-step-1");
        picture(window, "earnings-weeks");
        click(window, "pgn-wallet-earned-step-2");
        picture(window, "earnings-months");
        click(window, "pgn-wallet-earned-step-0");
        report("every day");
        // The dates one wants (Robert, 28 Dec 2026): a year day by day, all of it, or two dates of one's own.
        auto* period = see<QComboBox>(window, "pgn-wallet-earned-period");
        need(chart->shown() == 30 && !visible(window, "pgn-wallet-earned-from"), "the latest thirty days first");
        period->setCurrentIndex(1);
        settle();
        need(chart->shown() == 365 && !chart->animating(), "a year day by day, and nothing falls on it");
        picture(window, "earnings-year");
        click(window, "pgn-wallet-earned-step-1");
        need(chart->shown() == 53, "the same year by week");
        picture(window, "earnings-year-weeks");
        click(window, "pgn-wallet-earned-step-0");
        period->setCurrentIndex(3);
        settle();
        need(chart->shown() == 45, "since the first reward");
        period->setCurrentIndex(4);
        see<QDateEdit>(window, "pgn-wallet-earned-from")->setDate(QDate::currentDate().addDays(-12));
        see<QDateEdit>(window, "pgn-wallet-earned-to")->setDate(QDate::currentDate().addDays(-3));
        settle();
        need(chart->shown() == 10, "two dates of one's own, both included");
        picture(window, "earnings-dates");
        see<QDateEdit>(window, "pgn-wallet-earned-from")->setDate(QDate::currentDate().addYears(-3));
        settle();
        need(chart->shown() == 366 && text("pgn-wallet-earnings-hint").contains("one year at most"), "a longer time is said to be cut");
        click(window, "pgn-wallet-earned-step-2");
        need(chart->shown() == 37 - (QDate::currentDate().addDays(-3).month() != QDate::currentDate().month()) && !text("pgn-wallet-earnings-hint").contains("one year at most"), "by month, all of it");
        picture(window, "earnings-dates-months");
        click(window, "pgn-wallet-earned-step-0");
        period->setCurrentIndex(0);
        settle();
        report("the dates one wants");
        // With the keys, then with the mouse, to the entries of that day.
        chart->setFocus(Qt::TabFocusReason);
        press(Qt::Key_Left);
        press(Qt::Key_Left);
        press(Qt::Key_Left);
        need(chart->chosen() == 26, "the arrows go from day to day");
        picture(window, "earnings-chosen");
        press(Qt::Key_Return);
        settle(80);
        need(visible(window, "pgn-wallet-transactions"), "Enter opens the history of that day");
        auto* table = see<QTableWidget>(window, "pgn-wallet-transactions");
        int rows = 0;
        for (int i = 0; i < table->rowCount(); ++i) rows += !table->isRowHidden(i);
        need(rows == 1, "with its rewards only");
        picture(window, "earnings-to-history");
        tab(window, "Balances");
        need(visible(window, "pgn-wallet-earned-summary"), "the balance page says what today brought");
        picture(window, "balances-earned");
        click(window, "pgn-wallet-earned-summary");
        need(visible(window, "pgn-wallet-earnings-chart"), "and leads here");
        // 4. The unexpected: another chain in the file, then a damaged one.
        panel->earnings()->source = [&] { return std::pair(file, QString(64, 'b')); };
        need(!pgn::wallet::readEarnings(file, QString(64, 'b'), {scriptOf(mine)}), "the rewards of another chain are refused");
        const auto broken = home.path() + "/broken.sqlite";
        { QFile bad(broken); need(bad.open(QIODevice::WriteOnly) && bad.write(QByteArray(5000, 'x')) == 5000, "a damaged file"); }
        need(!pgn::wallet::readEarnings(broken, genesis, {scriptOf(mine)}) && !pgn::wallet::readEarnings(home.path() + "/none", genesis, {scriptOf(mine)}) && !QFile::exists(home.path() + "/none"), "a damaged or missing file gives nothing, and none is made");
        panel->earnings()->source = [&] { return std::pair(file, genesis); };
        // 5. A great many, and small windows.
        for (int i = 0; i < 20000; ++i) pay(noon.addDays(-44).addSecs(i * 170), i % 9 ? rewards::Kind::Audit : rewards::Kind::Gold, coin / 7, mine);
        QElapsedTimer clock;
        clock.start();
        need(pgn::wallet::readEarnings(file, genesis, {scriptOf(mine)})->hours.size() > 900, "twenty thousand rewards");
        const auto quarters = pgn::wallet::readEarnings(file, genesis, {scriptOf(mine)})->hours;
        need(std::ranges::all_of(quarters, [](const auto& one) { return one.hour % 900 == 0; }) && std::ranges::any_of(quarters, [](const auto& one) { return one.hour % 3600 == 1800; }), "kept by quarters: a day may turn at half past in universal time");
        std::cout << "READ 20 000 rewards in " << clock.elapsed() << " ms, beside the interface\n";
        read();
        tab(window, "Earnings");
        for (const auto size : {QSize(960, 555), QSize(1280, 640), QSize(1920, 920)}) {
            window.resize(size);
            settle(80);
            if (window.width() > size.width() || window.height() > size.height()) std::cout << "CUT needs " << window.width() << "x" << window.height() << " in " << size.width() << "x" << size.height() << "\n";
            picture(window, QString("earnings-%1").arg(size.width()));
        }
        // 6. Crossed with the rest: covered sums, another wallet.
        tab(window, "Balances");
        click(window, "pgn-wallet-hide-amounts");
        tab(window, "Earnings");
        settle();
        need(text("pgn-wallet-earned-month").contains("\u2022") && !chart->accessibleDescription().contains(QRegularExpression("[0-9][.][0-9]")) && chart->accessibleDescription().contains("\u2022"), "covered with the other sums");
        picture(window, "earnings-covered");
        panel->resetDisplayedWallet(); // looked at before the next read answers: this test's next wallet is the same one
        need(text("pgn-wallet-earned-today") == QString(QChar(0x2014)), "the sums of a wallet leave with it");
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (after " << checks << " checks)\n";
        try { picture(window, "FAILED"); } catch (...) {}
        std::cerr.flush();
        std::_Exit(1);
    }
    std::cout << "PASS " << checks << " checks: what mining brought" << std::endl;
}
