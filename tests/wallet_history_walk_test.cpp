// The history as people use it: days, dates, a note, a payment made again, a proof to share, a table to take away. Real
// clicks and keys on an offscreen window, no Core, no key.
// Usage: pgn-wallet-history-walk [folder for the pictures]
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "ui/wallet_history_tools.h"
#include "wallet/payment_journal.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <QComboBox>
#include <QDateEdit>
#include <QFile>
#include <QMainWindow>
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
    QApplication::setOrganizationName("PGN");
    QApplication::setApplicationName("history walk");
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    if (argc > 1) { folder = QString::fromLocal8Bit(argv[1]); QDir().mkpath(folder); }
    const auto robert = address(1), stranger = address(4), mine = address(60);
    FakeCore core;
    core.spell = [](const QString& address) { return otherSpelling(address); };
    const auto noon = QDateTime(QDate::currentDate(), QTime(0, 5)); // the first minutes of today: before now at any hour but the first
    const auto at = [&](int days, int minutes) { return noon.addDays(-days).addSecs(minutes * 60).toSecsSinceEpoch(); };
    QMainWindow window;
    const auto field = [&](const char* name) { return see<QLineEdit>(window, name); };
    const auto text = [&](const char* name) { return visible(window, name) ? see<QLabel>(window, name)->text() : QString(); };
    const auto shown = [&] { int rows = 0; auto* table = see<QTableWidget>(window, "pgn-wallet-transactions"); for (int i = 0; i < table->rowCount(); ++i) rows += !table->isRowHidden(i); return rows; };
    const auto row = [&](int i) { auto* table = see<QTableWidget>(window, "pgn-wallet-transactions"); clickAt(table->viewport(), QPoint(300, table->rowViewportPosition(i) + table->rowHeight(i) - 10)); };
    const auto report = [](const char* walk) { std::cout << "WALK " << walk << ": " << std::exchange(clicks, 0) << " clicks, " << std::exchange(keys, 0) << " keys\n"; };
    try {
        // The dates themselves.
        const QDate day(2026, 3, 1);
        need(walletDayName(day, day) == "Today" && walletDayName(day.addDays(-1), day) == "Yesterday" && walletDayName(QDate(2026, 2, 26), day) == "Thursday 26 February" && walletDayName(QDate(2025, 12, 31), day) == "31 December 2025", "the names of the days");
        need(walletPeriod(HistoryPeriod::Week, day).first == QDate(2026, 2, 23) && walletPeriod(HistoryPeriod::Chosen, day, day, day.addDays(-3)) == std::pair(day.addDays(-3), day), "the periods, and two dates given the wrong way round");

        need(pgn::wallet::AddressBook::shared(true).save({"Robert", robert, {}, 0, {}}).isEmpty(), "Robert is a contact");
        NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
        auto* panel = new WalletAccountPanel(core.request(), [] { return true; }, &hub, true, false, nullptr);
        window.setCentralWidget(panel);
        window.resize(1440, 740);
        window.show();
        window.activateWindow();
        const auto read = [&] { core.tip += "+"; panel->refreshWallet(); settle(80); };

        // 1. The first time.
        read();
        tab(window, "History");
        need(text("pgn-wallet-history-empty").contains("No transactions yet") && !see<QPushButton>(window, "pgn-wallet-history-export")->isEnabled(), "an empty history says so, and there is nothing to export");
        picture(window, "empty");

        // 2. Every day.
        const auto sent = [&](int i) { return QString::number(0xb00 + i, 16).rightJustified(64, '2'); };
        core.entries = {FakeCore::entry("send", -20000000000LL, otherSpelling(robert), at(0, 2), 1, sent(1)), FakeCore::entry("receive", 50000000000LL, mine, at(0, 0), 2, sent(2)),
                        FakeCore::entry("immature", 1714285714286LL, mine, at(1, 300), 9, sent(3)), FakeCore::entry("send", -10000000000LL, otherSpelling(stranger), at(1, 200), 12, sent(4)),
                        FakeCore::entry("send", -30000000000LL, otherSpelling(robert), at(1, 100), 13, sent(5)), FakeCore::entry("generate", 1714285714286LL, mine, at(20, 100), 300, sent(6)),
                        FakeCore::entry("send", -40000000000LL, otherSpelling(robert), at(45, 100), 900, sent(7))};
        read();
        auto* table = see<QTableWidget>(window, "pgn-wallet-transactions");
        need(table->item(0, 0)->data(HistoryDay) == "Today" && !table->item(1, 0)->data(HistoryDay).isValid() && table->item(2, 0)->data(HistoryDay) == "Yesterday", "each day has its name, once");
        need(table->item(0, 3)->data(HistoryDay) == "+2.9999984700", "and its sum, fees included");
        need(table->item(2, 3)->data(HistoryDay) == "-4.0000030600", "a reward that can't be spent yet is not in the sum");
        picture(window, "days");
        // Two people in one transaction: Core repeats its fee on each line. And a payment given up in the wallet.
        const auto before = core.entries;
        auto one = FakeCore::entry("send", -10000000000LL, otherSpelling(robert), at(0, 3), 1, sent(8)), other = FakeCore::entry("send", -20000000000LL, otherSpelling(stranger), at(0, 3), 1, sent(8)), gone = FakeCore::entry("send", -40000000000LL, otherSpelling(robert), at(0, 3), 0, sent(9));
        other.insert("vout", 1);
        gone.insert("abandoned", true);
        for (const auto& entry : {one, other, gone}) core.entries.prepend(entry);
        read();
        need(table->item(0, 3)->data(HistoryDay) == "-0.0000030600", "the fee of a payment to two people counts once, and an abandoned payment not at all");
        const auto paper = QString::fromUtf8(walletHistoryCsv({one, other, gone}, [](const QString&) { return QString(); }, "tPGN")).split("\r\n");
        need(paper[1].contains(",-1.0000000000,-0.0000015300,") && paper[2].contains(",-2.0000000000,,") && paper[3].contains(",,,tPGN,") && paper[3].contains("Abandoned"), "in the file too: its columns can be added");
        core.entries = before;
        read();
        row(0);
        click(window, "pgn-wallet-entry-note");
        type("Bread, and =the rest");
        press(Qt::Key_Return);
        settle();
        need(table->item(0, 2)->text().startsWith("Robert \u00b7 Bread"), "the note is in the list beside the name");
        click(window, "pgn-wallet-entry-note");
        type(" again");
        row(1);
        settle();
        need(pgn::wallet::PaymentJournal::shared(true).note(sent(1)) == "Bread, and =the rest again" && field("pgn-wallet-entry-note")->text().isEmpty() && table->item(0, 2)->text().contains("the rest again"), "leaving the line keeps the note, in the table too, and the next entry has its own");
        click(window, "pgn-wallet-history-search");
        type("bread");
        need(shown() == 1, "a note is found by the search");
        picture(window, "found-by-note");
        press(Qt::Key_A, Qt::ControlModifier);
        press(Qt::Key_Delete);
        auto* period = see<QComboBox>(window, "pgn-wallet-history-period");
        for (const auto& [choice, rows] : {std::pair(1, 2), std::pair(2, 5), std::pair(3, 6), std::pair(0, 7)}) {
            click(period);
            settle(60);
            period->hidePopup();
            period->setFocus();
            press(Qt::Key_Home);
            for (int i = 0; i < choice; ++i) press(Qt::Key_Down);
            settle(30);
            need(period->currentIndex() == choice && shown() == rows, "the dates chosen: " + period->currentText().toStdString());
        }
        press(Qt::Key_End);
        settle(40);
        need(visible(window, "pgn-wallet-history-from") && shown() == 6, "two dates of one's own");
        picture(window, "own-dates");
        press(Qt::Key_Home);
        report("every day");
        row(0);
        click(window, "pgn-wallet-entry-again");
        need(visible(window, "pgn-wallet-recipient") && pgn::wallet::checkAddress(field("pgn-wallet-recipient")->text(), true).script == pgn::wallet::checkAddress(robert, true).script && field("pgn-wallet-amount")->text() == "2", "Pay again fills Send");
        tab(window, "History");
        click(window, "pgn-wallet-entry-proof");
        const auto proof = QApplication::clipboard()->text();
        need(proof.contains(sent(1)) && proof.contains("2 tPGN") && !proof.contains("Bread"), "the proof has the payment and not the note");

        // 3. Clumsy, and the unexpected.
        const auto path = home.path() + "/history.csv";
        panel->chooseExport = [] { return QString(); };
        click(window, "pgn-wallet-history-export");
        panel->chooseExport = [] { return QString("/no/such/folder/history.csv"); };
        click(window, "pgn-wallet-history-export");
        need(text("pgn-wallet-history-status").contains("could not be saved"), "a folder that does not exist is said");
        panel->chooseExport = [path] { return path; };
        click(window, "pgn-wallet-history-export");
        need(text("pgn-wallet-history-status").contains("7 entries saved"), "the table is written");
        QFile csv(path);
        need(csv.open(QIODevice::ReadOnly), "and is there");
        const auto lines = QString::fromUtf8(csv.readAll()).split("\r\n", Qt::SkipEmptyParts);
        need(lines.size() == 8 && lines[1].contains(",Sent,\"Robert\",") && lines[1].contains(",-2.0000000000,-0.0000015300,tPGN,\"Bread, and =the rest again\""), "one line for each entry, with its name, its numbers and its note");
        need(!lines[2].contains("Robert") && lines[2].contains(",Received,"), "a payment received names nobody");
        csv.close();
        report("export");

        // Somebody comes near: every sum is covered at once, everywhere, and stays covered.
        const auto told = [&] {
            QString all;
            for (const auto* page : {"Balances", "Send", "Receive", "Contacts", "History"}) {
                tab(window, page);
                settle(60);
                for (auto* label : window.findChildren<QLabel*>()) if (label->isVisible()) all += label->text() + ' ' + label->toolTip() + ' ' + label->accessibleName() + '\n';
                for (auto* one : window.findChildren<QWidget*>("pgn-wallet-flow")) if (one->isVisible()) all += one->accessibleDescription() + '\n';
                picture(window, QString("covered-%1").arg(QString(page).toLower()));
            }
            return all;
        };
        tab(window, "Balances");
        click(window, "pgn-wallet-hide-amounts");
        settle();
        const auto covered = told();
        for (const auto* sum : {"3517420194", "171.4285714286", "2.0000000000", "5.0000000000", "3.0000000000"}) need(!covered.contains(sum), std::string("no sum is left on the screen: ") + sum);
        need(QSettings().value("wallet/hide_amounts").toBool() && covered.contains("\u2022\u2022"), "and the choice is kept for the next opening");
        tab(window, "Send");
        const auto fill = [&](const char* name, const QString& value) { click(window, name); press(Qt::Key_A, Qt::ControlModifier); press(Qt::Key_Delete); type(value); };
        fill("pgn-wallet-recipient", robert);
        fill("pgn-wallet-amount", "3.25");
        settle(500);
        need(text("pgn-wallet-send-total").contains("3.25") && !text("pgn-wallet-send-left").contains("12"), "what is being paid stays readable, what is left does not show");
        picture(window, "covered-paying");
        fill("pgn-wallet-recipient", {});
        fill("pgn-wallet-amount", {});
        tab(window, "Balances");
        click(window, "pgn-wallet-hide-amounts");
        settle();
        need(!see<QLabel>(window, "pgn-wallet-balance-available")->text().contains("\u2022"), "one press shows them again");
        core.failure = "getbalances";
        read();
        need(text("pgn-wallet-balance-hint").contains("Last known balance"), "a balance that could not be read again is an old one");
        for (int i = 0; i < 2; ++i) click(window, "pgn-wallet-hide-amounts");
        settle();
        need(text("pgn-wallet-balance-hint").contains("Last known balance") && !panel->property("pgn_wallet_balance_known").toBool(), "covering the sums does not make it today's balance");
        tab(window, "Send");
        need(text("pgn-wallet-send-available").contains(QChar(0x2014)), "and nothing is prepared on it");
        core.failure.clear();
        read();
        need(!text("pgn-wallet-send-available").contains(QChar(0x2014)), "until it is read again");
        tab(window, "Balances");
        tab(window, "History");
        report("covering the sums");

        // What happened while nobody looked.
        tab(window, "Balances");
        core.entries.prepend(FakeCore::entry("receive", 70000000000LL, mine, QDateTime::currentSecsSinceEpoch() + 5, 0, QString(64, 'c')));
        core.entries.prepend(FakeCore::entry("send", -20000000000LL, otherSpelling(robert), QDateTime::currentSecsSinceEpoch() + 6, 0, QString(64, 'd')));
        read();
        auto* news = see<WalletNotice>(window, "pgn-wallet-news");
        need(news->text().startsWith("7 tPGN received") && window.findChild<QTabWidget*>()->tabText(4) == "History (1)", "coins received are told, and counted on the tab");
        picture(window, "news-received");
        click(window, "pgn-wallet-hide-amounts");
        need(!news->text().contains("7 tPGN") && news->text().contains("received"), "covering the sums covers the one in the news");
        click(window, "pgn-wallet-hide-amounts");
        need(news->text().startsWith("7 tPGN received"), "and shows it again");
        click(*news, "pgn-wallet-notice-act");
        settle();
        need(visible(window, "pgn-wallet-transactions") && window.findChild<QTabWidget*>()->tabText(4) == "History" && !visible(window, "pgn-wallet-news"), "seen once, no longer told");
        tab(window, "Balances");
        read();
        need(!visible(window, "pgn-wallet-news"), "and not again");
        { auto one = core.entries[0].toObject(); one.insert("confirmations", 1); core.entries[0] = one; }
        read();
        need(visible(window, "pgn-wallet-news") && news->text().contains("is in a block"), "a payment that enters its block is told");
        picture(window, "news-in-a-block");
        core.entries.prepend(FakeCore::entry("send", -30000000000LL, robert, QDateTime::currentSecsSinceEpoch() + 7, 0, QString(64, 'e')));
        read();
        core.evicted.append(QString(64, 'e'));
        read();
        need(!news->text().contains("no longer waits"), "one answer is not enough to say that a payment is no longer held");
        read();
        core.failure = "listtransactions";
        read();
        need(!news->text().contains("no longer waits"), "nor two, while the history can't be read again: a block may hold it");
        core.failure.clear();
        read();
        need(visible(window, "pgn-wallet-news") && news->text().contains("no longer waits at this node") && news->text().contains("don't send it twice"), "a payment the node has let go is told");
        picture(window, "news-let-go");
        { auto one = core.entries[0].toObject(); one.insert("confirmations", -1); core.entries[0] = one; }
        read();
        need(visible(window, "pgn-wallet-news") && news->text().contains("will not arrive"), "a payment replaced by another is told");
        picture(window, "news-will-not-arrive");
        core.entries.removeAt(0);
        tab(window, "History");
        core.entries.removeAt(0);
        core.entries.removeAt(0);
        read();
        report("news");

        // 4. A great many: the search goes back to the first payment by itself.
        for (int i = 0; i < 1200; ++i) core.entries.append(FakeCore::entry(i % 3 ? "generate" : "send", i % 3 ? 100000000000LL : -500000000LL, i % 3 ? mine : otherSpelling(i == 1197 ? address(9) : stranger), at(60 + i / 6, i % 6 * 60), 1000 + i, sent(1000 + i)));
        read();
        need(visible(window, "pgn-wallet-history-older"), "the first hundred are read at once");
        QElapsedTimer clock;
        clock.start();
        click(window, "pgn-wallet-history-search");
        type(otherSpelling(address(9)).left(20));
        until([&] { return shown() == 1; }, 4000, "the oldest payment is found without asking for older entries");
        std::cout << "FOUND among " << table->rowCount() << " in " << clock.elapsed() << " ms\n";
        need(!visible(window, "pgn-wallet-history-older") && table->rowCount() == 1207, "the whole history is there");
        press(Qt::Key_A, Qt::ControlModifier);
        clock.restart();
        press(Qt::Key_Delete);
        std::cout << "SHOWN again in " << clock.elapsed() << " ms\n";
        for (const auto size : {QSize(960, 555), QSize(1280, 640), QSize(1920, 920)}) {
            window.resize(size);
            settle(100);
            if (window.width() > size.width() || window.height() > size.height()) std::cout << "CUT needs " << window.width() << "x" << window.height() << " in " << size.width() << "x" << size.height() << "\n";
            picture(window, QString("many-%1").arg(size.width()));
        }
        window.resize(1440, 740);
        settle(80);
        QFile::remove(path);
        panel->resetDisplayedWallet();
        settle(120);
        tab(window, "History");
        click(window, "pgn-wallet-history-export");
        until([&] { return QFile::exists(path); }, 6000, "an export takes the whole history, not its first hundred");
        need(csv.open(QIODevice::ReadOnly) && csv.readAll().count('\n') == 1208, "to the last line");
        report("a great many");
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (after " << checks << " checks)\n";
        try { picture(window, "FAILED"); } catch (...) {}
        std::cerr.flush();
        std::_Exit(1);
    }
    std::cout << "PASS " << checks << " checks: the history by hand" << std::endl;
}
