// An answer that comes late: asked for another wallet, before a newer question, or for a page that is no longer looked at.
// Each question of the wallet waits here until the test lets its answer go, in the order the test chooses.
// Usage: pgn-wallet-late-answers-test
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <QMainWindow>
#include <QSettings>
#include <QTemporaryDir>
using namespace human;
using namespace pgn::ui;

struct SlowCore : FakeCore {
    struct Late { QString method; std::function<void()> answer; };
    QList<Late> late;
    bool holds{};
    // What Core knew when it was asked is what it answers, however late.
    std::function<void(const QString&, const QJsonArray&, Done)> slowly()
    {
        return [this](const QString& method, const QJsonArray& args, Done done) {
            if (!holds) return answer(method, args, done);
            QJsonValue value;
            QString error;
            answer(method, args, [&](QJsonValue v, QString e) { value = v; error = e; });
            late.append({method, [done, value, error] { done(value, error); }});
        };
    }
    int waiting(const QString& method) const { return int(std::ranges::count(late, method, &Late::method)); }
    // The first question of this kind that waits, or the last one.
    void let(const QString& method, bool last = false)
    {
        for (qsizetype k = 0; k < late.size(); ++k) {
            const auto i = last ? late.size() - 1 - k : k;
            if (late[i].method != method) continue;
            const auto one = late.takeAt(i);
            one.answer();
            return settle(60);
        }
        throw std::runtime_error("nothing asked: " + method.toStdString());
    }
    void letAll() { while (!late.isEmpty()) { late.takeFirst().answer(); settle(5); } settle(80); }
};

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir home;
    qputenv("PGN_HORIZON_HOME", home.path().toUtf8());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    QApplication app(argc, argv);
    QApplication::setOrganizationName("PGN");
    QApplication::setApplicationName("late answers");
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    QMainWindow window;
    try {
        const auto now = QDateTime::currentSecsSinceEpoch();
        const auto fill = [&](FakeCore& core, const QString& name, int entries, QChar digit, const QString& to) {
            core.name = name;
            core.tip = name + "1";
            for (int i = 0; i < entries; ++i) {
                auto one = FakeCore::entry(i % 2 ? "receive" : "generate", 10000000000LL + i, to, now - 600LL * (i + 1), i + 1, digit + QString::number(i + 1, 16).rightJustified(63, '0'));
                one.insert("blockheight", 200000 - i);
                core.entries.append(one);
            }
        };
        SlowCore first, second;
        fill(first, "First", 260, 'a', address(1));
        fill(second, "Second", 120, 'b', address(2));
        first.trusted = 11110000000000LL;
        second.trusted = 22220000000000LL;
        NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
        auto* panel = new WalletAccountPanel(first.slowly(), [] { return true; }, &hub, true, false, nullptr);
        window.setCentralWidget(panel);
        window.resize(1440, 740);
        window.show();
        window.activateWindow();
        auto* table = panel->findChild<QTableWidget*>("pgn-wallet-transactions");
        auto* send = [&]() -> WalletSendPage* { for (auto* one : panel->findChildren<QWidget*>()) if (auto* found = dynamic_cast<WalletSendPage*>(one)) return found; return nullptr; }();
        const auto text = [&](const char* name) { return panel->findChild<QLabel*>(name)->text(); };
        const auto rows = [&] { return panel->property("pgn_wallet_history_rows").toInt(); };
        const auto txidAt = [&](int row) { return table->item(row, 0) ? table->item(row, 0)->data(HistoryEntry).toJsonObject().value("txid").toString() : QString(); };
        const auto stateAt = [&](int row) { return table->item(row, 0)->data(HistoryEntry).toJsonObject().value("confirmations").toInteger(); };
        // Everything that names a wallet, or gives a figure of it.
        const auto screen = [&] {
            QStringList all;
            for (auto* label : panel->findChildren<QLabel*>()) if (!label->objectName().isEmpty()) all.append(label->objectName() + '=' + label->text());
            for (auto* one : panel->findChildren<QTableWidget*>()) for (int r = 0; r < one->rowCount(); ++r) for (int c = 0; c < one->columnCount(); ++c) if (auto* item = one->item(r, c)) all.append(item->text());
            for (auto* bar : panel->findChildren<QTabBar*>()) for (int i = 0; i < bar->count(); ++i) all.append(bar->tabText(i));
            all.append(QString::number(rows()));
            return all;
        };
        panel->refreshWallet();
        settle(200);
        need(rows() == 100 && table->item(0, 0), "the first wallet is read");
        tab(window, "History");
        settle(150);

        // 1. Another wallet is chosen while the first one is being read: nothing it still says is shown.
        first.holds = true;
        first.block();
        panel->refreshWallet();
        need(first.waiting("getwalletinfo") == 1 && first.waiting("getbalances") == 1 && first.waiting("listreceivedbyaddress") == 1, "the first wallet was asked");
        first.let("getwalletinfo");
        need(first.waiting("listtransactions") == 1, "and its history too");
        panel->findChild<QPushButton*>("pgn-wallet-lock")->click();
        need(first.waiting("walletlock") == 1, "and to lock itself");
        panel->selectProvider(second.slowly(), [] { return true; }, false);
        panel->refreshWallet();
        settle(200);
        need(rows() == 100 && txidAt(0).startsWith('b'), "the second wallet is on screen");
        const auto calm = screen();
        first.letAll();
        need(screen() == calm, "no late answer of the first wallet changes anything");
        need(!calm.join(' ').contains("a0000000"), "nor is there any trace of it");

        // 2. Two readings of the same wallet, answered in the wrong order: the newer one stays.
        const auto patience = send->unheardMs;
        send->unheardMs = 0;
        second.holds = true;
        second.trusted = 33330000000000LL;
        second.block();
        panel->refreshWallet();
        second.trusted = 44440000000000LL;
        second.block();
        settle(5);
        panel->refreshWallet();
        need(second.waiting("getwalletinfo") == 2, "asked twice");
        second.let("getbalances", true);
        second.let("getwalletinfo", true);
        second.let("listtransactions", true);
        const auto newest = stateAt(0);
        const auto after = screen();
        need(after.join(' ').contains("4444"), "the newer balance is shown");
        second.letAll();
        need(stateAt(0) == newest && !screen().join(' ').contains("3333"), "the older answers come last, and are not shown");
        send->unheardMs = patience;

        // 3. Older entries are on their way when a block comes: what was read before it does not come back over it.
        second.holds = false;
        panel->refreshWallet();
        settle(100);
        second.holds = true;
        click(window, "pgn-wallet-history-older");
        need(second.waiting("listtransactions") == 1, "older entries were asked");
        second.block();
        send->unheardMs = 0;
        settle(5);
        panel->refreshWallet();
        send->unheardMs = patience;
        second.let("getwalletinfo", true);
        second.let("listtransactions", true); // the new reading: its first page
        second.let("listtransactions", true); // and the older entries, asked again by itself
        const auto deep = stateAt(0);
        need(rows() == 120, "all of it was read, as asked before the block");
        second.letAll();
        need(rows() == 120 && stateAt(0) == deep, "the answer of before the block is let go");

        // 4. The user turned to another page, or asked something else, while older entries came: the screen stays there.
        first.holds = second.holds = false;
        panel->selectProvider(first.slowly(), [] { return true; }, false);
        panel->refreshWallet();
        settle(150);
        tab(window, "History");
        need(rows() == 100, "the first wallet again");
        first.holds = true;
        click(window, "pgn-wallet-history-older");
        click(window, "pgn-work-page-next");
        click(window, "pgn-work-page-first");
        const auto top = txidAt(0);
        first.letAll();
        need(rows() == 200 && txidAt(0) == top && see<QLineEdit>(window, "pgn-work-page-input")->text() == "1", "the page chosen since stays on screen");
        // Several questions in a row, faster than they are answered: only the last one shows.
        first.holds = false;
        for (int i = 0; i < 40000; ++i) { auto one = FakeCore::entry("generate", 5000000000LL, address(1), now - 600LL * (i + 300), i + 300, 'c' + QString::number(i, 16).rightJustified(63, '0')); one.insert("blockheight", 199000 - i); first.entries.append(one); }
        auto* search = see<QLineEdit>(window, "pgn-wallet-history-search");
        search->setText("c00000");
        until([&] { return rows() == 40260; }, 60000, "all of it is read for the search");
        for (const auto* words : {"generate", "a000", "b000", "a00000000001"}) search->setText(words);
        search->setText(first.entries[17].toObject().value("txid").toString());
        for (int i = 0; i < 400 && table->rowCount() != 1; ++i) settle(10);
        QStringList seen;
        for (int i = 0; i < 60; ++i) { seen.append(QString::number(table->rowCount()) + txidAt(0)); settle(10); }
        seen.removeDuplicates();
        need(seen.size() == 1 && txidAt(0) == first.entries[17].toObject().value("txid").toString(), "the last search, and never an older one after it");

        // 5. The same with a long history: another wallet is chosen while it is sorted on another thread.
        search->clear();
        search->setText("c0000");
        panel->selectProvider(second.slowly(), [] { return true; }, false);
        panel->refreshWallet();
        for (int i = 0; i < 100; ++i) {
            settle(10);
            for (int row = 0; row < table->rowCount(); ++row) if (txidAt(row).startsWith('c') || txidAt(row).startsWith('a')) throw std::runtime_error("a line of the other wallet");
        }
        need(rows() == 100 && txidAt(0).startsWith('b'), "it does not wait for the other one, and no line of the other wallet ever shows");

        // 6. A new address asked to a wallet that is no longer on screen, and an export of it.
        tab(window, "Receive");
        second.holds = true;
        const auto proposed = text("pgn-wallet-receiving-address");
        click(window, "pgn-wallet-create-address");
        need(second.waiting("getnewaddress") == 1, "an address is asked");
        first.entries = QJsonArray();
        first.tip += "+";
        panel->selectProvider(first.slowly(), [] { return true; }, false);
        panel->refreshWallet();
        settle(100);
        const auto quiet = screen();
        second.letAll();
        need(screen() == quiet && see<QPushButton>(window, "pgn-wallet-create-address")->isEnabled(), "the address of the other wallet is not proposed here");
        std::cout << "PASS " << checks << " checks: late answers are let go" << std::endl;
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (after " << checks << " checks)" << std::endl;
        if (argc > 1) { folder = QString::fromLocal8Bit(argv[1]); QDir().mkpath(folder); try { picture(window, "FAILED"); } catch (...) {} }
        std::_Exit(1);
    }
    std::_Exit(0);
}
