// The coins on their way, as people see them: an empty wallet, rewards that ripen, a payment followed from its departure
// to its last confirmation, a block that arrives, a node that stops. Real clicks and keys; the time of the picture is
// given by the test, so each instant is looked at. The last part measures what the motion costs.
// Usage: pgn-wallet-flow-walk [folder for the pictures]
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "ui/wallet_flow.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <QMainWindow>
#include <QProxyStyle>
#include <QTemporaryDir>
#include <ctime>
using namespace human;
using namespace pgn::ui;

namespace {
// The setting of the system "no animations", as Horizon reads it everywhere.
struct Motion : QProxyStyle {
    bool on = true;
    int styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget, QStyleHintReturn* data) const override
    {
        return hint == SH_Widget_Animation_Duration ? (on ? 200 : 0) : QProxyStyle::styleHint(hint, option, widget, data);
    }
};
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir home;
    qputenv("PGN_HORIZON_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    auto* motion = new Motion;
    app.setStyle(motion);
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    if (argc > 1) { folder = QString::fromLocal8Bit(argv[1]); QDir().mkpath(folder); }
    const auto robert = address(1), stranger = address(4), mine = address(60);
    FakeCore core;
    core.spell = [](const QString& address) { return otherSpelling(address); };
    core.immature = 0;
    core.addresses = {QJsonObject{{"address", mine}, {"label", "Savings"}, {"amount", 0}, {"txids", QJsonArray{}}}};
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto reward = [&](int confirmations, qint64 amount) {
        core.entries.append(FakeCore::entry("immature", amount, mine, now - confirmations * 540, confirmations, QString::number(0xa000 + core.entries.size(), 16).rightJustified(64, '1')));
        core.immature += amount;
    };
    const auto report = [](const char* walk) { std::cout << "WALK " << walk << ": " << std::exchange(clicks, 0) << " clicks, " << std::exchange(keys, 0) << " keys\n"; };
    QMainWindow window;
    try {
        NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
        auto* panel = new WalletAccountPanel(core.request(), [] { return true; }, &hub, true, false, nullptr);
        window.setCentralWidget(panel);
        window.resize(1440, 740);
        window.show();
        window.activateWindow();
        auto* flow = static_cast<WalletFlowView*>(see(window, "pgn-wallet-flow"));
        qint64 instant = 1000;
        flow->setClock([&] { return instant; });
        const auto read = [&] { panel->refreshWallet(); settle(60); };
        const auto at = [&](qint64 after, const char* name) { instant += after; flow->update(); settle(20); if (name) picture(window, name); };
        need(pgn::wallet::AddressBook::shared(true).save({"Robert", robert, {}, 0, {}}).isEmpty(), "Robert is a contact");

        // 1. An empty wallet.
        read();
        picture(window, "empty-wallet");
        need(flow->accessibleDescription() == "No coin is on its way." && flow->interval() == 0, "nothing on its way: nothing moves");

        // 2. Every day: rewards that ripen, looked at with the mouse, then with the keys.
        for (const int confirmations : {3, 9, 10, 24, 37, 51, 66, 80, 93, 100}) reward(confirmations, confirmations % 3 ? 1714285714286LL : 285714285714LL);
        panel->resetDisplayedWallet();
        read();
        need(flow->model().rewards().size() == 10 && !flow->model().arrival(), "ten rewards in their place, and none said to have just arrived");
        need(std::abs(flow->model().blockSeconds() - 540) < 1, "the time between two blocks is measured on the wallet's own blocks");
        need(flow->interval() == 83, "what waits is alive, at the slow pace");
        at(4000, "rewards-ripening");
        need(flow->model().ripening() == core.immature, "every coin is counted once");
        clickAt(flow, QPoint(3, 3)); // beside every coin
        need(visible(window, "pgn-wallet-flow"), "a click beside a coin does nothing");
        flow->setFocus(Qt::TabFocusReason);
        press(Qt::Key_Right);
        picture(window, "first-coin-by-keyboard");
        press(Qt::Key_Return);
        need(visible(window, "pgn-wallet-transactions"), "Enter opens the entry of the coin");
        picture(window, "its-entry");
        report("rewards");

        // The oldest reward ripens: the block passes, everything goes one step on, the coin falls into the balance.
        tab(window, "Balances");
        const auto before = core.trusted;
        core.block();
        read();
        need(flow->model().blockAt() == instant && flow->interval() == 33, "a block is seen at once, and the picture quickens");
        at(500, "block-passes");
        at(700, "reward-lands");
        need(flow->model().arrival() && flow->model().arrival()->amount == core.trusted - before && flow->model().rewards().size() == 9, "what is said to arrive is what the balance has gained");
        at(12000, nullptr);
        settle(120);
        need(flow->interval() == 83, "then it slows down again");
        core.block();
        reward(1, 1714285714286LL);
        read();
        need(flow->model().rewards().size() == 10, "a reward just found is there");
        at(900, "new-reward");
        at(12000, nullptr);
        report("blocks");

        // 3. A payment, followed to its end.
        tab(window, "Send");
        click(window, "pgn-payee-0");
        type("12.5");
        press(Qt::Key_Return);
        until([&] { auto* front = QApplication::activeModalWidget(); return front && see<QPushButton>(*front, "pgn-wallet-review-send")->isEnabled(); }, 5000, "the review");
        click(*QApplication::activeModalWidget(), "pgn-wallet-review-send");
        settle(120);
        need(visible(window, "pgn-wallet-way"), "the payment is followed where it was made");
        auto* way = static_cast<WalletFlowView*>(see(window, "pgn-wallet-way"));
        settle(600);
        picture(window, "payment-just-sent");
        need(way->interval() > 0 && way->model().payments().size() == 1 && way->model().rewards().isEmpty(), "that payment only, and it is alive");
        tab(window, "Balances");
        read();
        const auto step = [&] { return flow->model().payments().isEmpty() ? -1 : int(flow->model().payments().first().step); };
        need(step() == 0 && flow->model().payments().first().to == "Robert" && way->interval() == 0, "sent, to Robert, and not yet seen by anyone");
        at(2000, "payment-sent");
        core.relayed = true;
        core.tip += "+"; // something new to read
        read();
        need(step() == 1, "seen: another node has asked for it");
        at(2000, "payment-seen");
        core.block();
        read();
        need(step() == 2, "in a block");
        at(700, "payment-enters-a-block");
        for (int i = 0; i < 4; ++i) { at(9000, nullptr); core.block(); read(); }
        at(2000, "payment-nearly-settled");
        need(step() == 2, "five confirmations: not said settled yet");
        core.block();
        read();
        need(step() == 3, "settled at the sixth");
        tab(window, "Send");
        picture(window, "payment-settled-on-send");
        tab(window, "Balances");
        at(2000, "payment-settled");
        report("a payment to its end");

        // 4. The unexpected: coins received, a node that stops.
        core.entries.prepend(FakeCore::entry("receive", 870000000000LL, mine, now, 0, QString(64, '8')));
        { auto second = FakeCore::entry("receive", 10000000000LL, mine, now, 0, QString(64, '8')); second.insert("vout", 1); core.entries.prepend(second); }
        core.pending = 880000000000LL;
        core.tip += "+";
        read();
        at(2500, "coins-coming-in");
        const auto incoming = [&] { return std::ranges::count_if(flow->model().payments(), &WalletFlowModel::Payment::incoming); };
        need(incoming() == 2, "two coins of one transaction are two coins");
        core.pending = 0;
        core.trusted += 880000000000LL;
        core.block();
        read();
        need(incoming() == 2 && flow->model().arrival() && flow->model().arrival()->amount == 880000000000LL, "both arrive");
        need(flow->model().arrival().has_value(), "coins received light the balance once they are in a block");
        at(900, "coins-received");
        core.reachable = false;
        read();
        need(!flow->model().rewards().isEmpty(), "the node stops: what was read stays");
        const auto place = flow->model().rewards().first().place(instant += 5000);
        at(60000, nullptr);
        need(flow->model().rewards().first().place(instant) == place, "no coin ripens without the node");
        core.reachable = true;

        // 5. A great many: a hundred blocks, five payments, small and large windows.
        core.entries = {};
        core.immature = 0;
        for (int i = 0; i < 5; ++i) core.entries.append(FakeCore::entry("send", -(i + 1) * 30000000000LL, i % 2 ? otherSpelling(robert) : stranger, now, i, QString(64, QChar('b' + i))));
        for (int i = 1; i <= 100; ++i) reward(i, 100000000000LL + (i * 7919 % 17) * 100000000000LL);
        panel->resetDisplayedWallet();
        read();
        need(flow->model().payments().size() == 3 && flow->model().morePayments() == 2, "three payments drawn, all five counted");
        need(flow->model().ripening() < core.immature && flow->accessibleDescription().contains("the latest ones are drawn"), "older rewards are not read yet: no hour is made up");
        for (const auto size : {QSize(960, 555), QSize(1280, 640), QSize(1440, 740), QSize(1920, 920)}) {
            window.resize(size);
            settle(80);
            if (window.width() > size.width() || window.height() > size.height()) std::cout << "CUT needs " << window.width() << "x" << window.height() << " in " << size.width() << "x" << size.height() << "\n";
            picture(window, QString("many-%1").arg(size.width()));
        }
        window.resize(1440, 740);
        settle(80);
        report("a great many");

        // 6. With the rest of Horizon: another page, the setting of the system, and the cost.
        tab(window, "History");
        settle(150);
        need(flow->interval() == 0, "nothing runs behind another page");
        tab(window, "Balances");
        settle(50);
        need(flow->interval() > 0, "and it goes on when one comes back");
        instant += 10000; // the clock of this walk only goes on when told to
        until([&] { return flow->interval() == 83; }, 2000, "then calms down once everything is in its place");
        motion->on = false;
        core.block();
        read();
        settle(120);
        need(flow->interval() == 0, "without animations nothing runs");
        picture(window, "no-animations");
        motion->on = true;
        QElapsedTimer real;
        real.start();
        flow->setClock([&] { return instant + real.elapsed(); });
        flow->update();
        read();
        const auto cost = [&](const char* what, int milliseconds) {
            const int frames = flow->frames();
            const auto start = std::clock();
            const auto from = real.elapsed();
            while (real.elapsed() - from < milliseconds) QApplication::processEvents(QEventLoop::WaitForMoreEvents, 10);
            const double seconds = (real.elapsed() - from) / 1000., spent = double(std::clock() - start) / CLOCKS_PER_SEC;
            std::cout << "COST " << what << ": " << int((flow->frames() - frames) / seconds + .5) << " pictures a second, " << int(1000 * spent / seconds + .5) / 10. << " % of one processor\n";
        };
        settle(2500);
        cost("a hundred rewards that wait", 3000);
        core.block();
        panel->refreshWallet();
        cost("a block that passes", 1300);
        tab(window, "History");
        settle(200);
        cost("another page", 2000);
        tab(window, "Balances");
        QImage canvas(flow->size(), QImage::Format_ARGB32_Premultiplied);
        QElapsedTimer drawing;
        drawing.start();
        for (int i = 0; i < 100; ++i) flow->render(&canvas);
        std::cout << "DRAWN in " << drawing.nsecsElapsed() / 100 / 1000 << " microseconds, " << flow->width() << "x" << flow->height() << "\n";
        report("with the rest");
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (after " << checks << " checks)\n";
        try { picture(window, "FAILED"); } catch (...) {}
        std::cerr.flush();
        std::_Exit(1);
    }
    std::cout << "PASS " << checks << " checks: the coins on their way" << std::endl;
}
