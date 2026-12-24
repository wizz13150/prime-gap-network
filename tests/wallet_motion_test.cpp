// The gestures of the Wallet: each one starts from a fact, never from the first reading; none runs behind another page,
// without the animations of the system or while the sums are covered; the last image is the exact one. The cost of each
// is measured: how many times it paints, how long an image takes, and that nothing paints once it is over.
// Usage: pgn-wallet-motion-test [folder for the pictures]
#include "ui/network_metrics_view.h"
#include "ui/vanity_motion.h"
#include "ui/wallet_backup_dialog.h"
#include "ui/wallet_console_view.h"
#include "ui/wallet_message_dialog.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "ui/wallet_motion.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <ctime>
#include <QMainWindow>
#include <QSettings>
#include <QProxyStyle>
#include <QTemporaryDir>
#include <QToolTip>
using namespace human;
using namespace pgn::ui;

namespace {
struct System : QProxyStyle { // its setting "no animations"
    bool on = true;
    int styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget, QStyleHintReturn* data) const override
    {
        return hint == SH_Widget_Animation_Duration ? (on ? 200 : 0) : QProxyStyle::styleHint(hint, option, widget, data);
    }
};
struct Paints : QObject { // how many times a widget is painted
    int count{};
    explicit Paints(QWidget* on) : QObject(on) { on->installEventFilter(this); }
    bool eventFilter(QObject*, QEvent* event) override { count += event->type() == QEvent::Paint; return false; }
};
// Played to its end: the pictures it took, then the second after it, where there must be none.
void cost(const char* what, QWidget* on, const std::function<bool()>& moving)
{
    Paints paints(on);
    QElapsedTimer clock;
    clock.start();
    while (moving() && clock.elapsed() < 6000) settle(5);
    const int played = paints.count;
    const auto took = clock.elapsed();
    settle(60);
    paints.count = 0;
    settle(1000);
    std::cout << "COST " << what << ": " << played << " pictures in " << took << " ms, " << paints.count << " in the second after\n";
    need(paints.count == 0, std::string("at rest: ") + what);
}
void drawn(const char* what, QWidget* widget, const QRegion& part = {}) // part: what moves; else all of it
{
    QImage canvas(widget->size(), QImage::Format_ARGB32_Premultiplied);
    QElapsedTimer clock;
    clock.start();
    const auto before = std::clock(); // the work of this program: the wall clock also counts what else the computer does
    for (int i = 0; i < 60; ++i) widget->render(&canvas, {}, part);
    const double each = double(std::clock() - before) * 1000 / CLOCKS_PER_SEC / 60;
    std::cout << "DRAWN " << what << " in " << each << " ms of work (" << double(clock.nsecsElapsed()) / 60e6 << " ms waited), " << widget->width() << "x" << widget->height() << "\n";
    need(each < 4, std::string("less than 4 ms: ") + what);
}
WalletRoll* rollOf(QWidget* label)
{
    for (auto* child : label->children()) if (auto* roll = dynamic_cast<WalletRoll*>(child)) return roll;
    throw std::runtime_error("no figures that roll here");
}
QImage still(QWidget* widget)
{
    QImage image(widget->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    widget->render(&image);
    return image;
}
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir home;
    qputenv("PGN_HORIZON_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    auto* system = new System;
    app.setStyle(system);
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    if (argc > 1) { folder = QString::fromLocal8Bit(argv[1]); QDir().mkpath(folder); }
    const auto robert = address(1), stranger = address(4), mine = address(60);
    FakeCore core;
    core.spell = [](const QString& address) { return otherSpelling(address); };
    core.addresses = {QJsonObject{{"address", mine}, {"label", "Savings"}, {"amount", 0}, {"txids", QJsonArray{}}}};
    QMainWindow window;
    try {
        NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
        auto* panel = new WalletAccountPanel(core.request(), [] { return true; }, &hub, true, false, nullptr);
        window.setCentralWidget(panel);
        window.resize(1440, 860);
        window.show();
        window.activateWindow();
        const auto read = [&] { panel->refreshWallet(); settle(60); };
        need(pgn::wallet::AddressBook::shared(true).save({"Robert", robert, {}, 0, {}}).isEmpty(), "Robert is a contact");
        read();
        const auto message = [&] { return visible(window, "pgn-wallet-send-message") ? see<QLabel>(window, "pgn-wallet-send-message")->text() : QString(); };

        // ---- 8A. The button tells the payment --------------------------------------------------------------------
        tab(window, "Send");
        settle(200);
        auto* send = dynamic_cast<WalletSendButton*>(see(window, "pgn-wallet-review-payment"));
        const auto fill = [&](const char* amount) { click(window, "pgn-payee-0"); type(amount); settle(500); };
        const auto confirm = [&] {
            press(Qt::Key_Return);
            until([&] { return QApplication::activeModalWidget(); }, 3000, "the review opens");
            auto* go = dynamic_cast<WalletCountdownButton*>(see(*QApplication::activeModalWidget(), "pgn-wallet-review-send"));
            need(go && go->movement().moving() && !go->isEnabled(), "the three seconds are drawn");
            if (pictures == 0) { go->movement().hold(1500); picture(window, "8-three-seconds"); go->movement().finish(); }
            until([&] { return go->isEnabled(); }, 5000, "Send opens after three seconds");
            click(go);
        };
        need(send->shown() == "Review payment…" && !send->movement().moving(), "nothing is told before a payment");
        fill("12.5");
        core.silence = "walletprocesspsbt"; // the wallet takes its time to sign
        confirm();
        need(send->text() == "Signing…" && send->shown() == "Signing…" && send->movement().moving(), "signing, said and drawn");
        send->movement().hold(700);
        picture(window, "8-signing");
        send->movement().finish();
        settle(500);
        need(send->shown() == "Signing…" && core.sent.isEmpty() && !message().contains("sent"), "no answer: it stays at the signature, and nothing says that it left");
        drawn("8A button", send);
        // Another wallet comes on screen: the button is a button again, at once.
        core.silence.clear();
        panel->resetDisplayedWallet();
        settle(100);
        need(send->shown() == "Review payment…" && !send->movement().moving(), "the story of a wallet leaves with it");
        fill("12.5");
        core.waits = true; // the node takes its time to answer
        confirm();
        need(send->text() == "Sending…" && core.sent.size() == 1, "the page is at once at the truth");
        need(send->shown() == "Signing…", "the button gives each step the time to be read, and is never ahead");
        until([&] { return send->shown() == "Sending…"; }, 2000, "then it says that the payment is leaving");
        send->movement().hold(520);
        picture(window, "8-sending");
        send->movement().finish();
        settle(1500);
        need(send->shown() == "Sending…" && !message().contains("sent"), "without the answer of the node, nobody is told that it left");
        core.waits = false;
        core.sent.removeLast();
        const auto draft = "draft" + QString::number(0xd0000 + core.drafts.size() - 1, 16);
        core.answer("sendrawtransaction", {draft}, core.held);
        need(message().startsWith("Payment sent to Robert"), "the words are there at once");
        until([&] { return send->shown() == "Payment sent"; }, 2000, "and the button follows");
        send->movement().hold(300);
        picture(window, "8-sent");
        send->movement().play(520, QEasingCurve::Linear); // held for its picture: played again
        cost("8A sent", send, [&] { return send->movement().moving(); });
        need(send->text() == "Review payment…" && !send->isEnabled(), "under it, the button is what it always was");
        fill("3");
        need(send->shown() == "Review payment…" && send->isEnabled(), "the first key of the next payment gives the button back");
        core.sendError = "Core RPC error (-25): " + QString("bad-txns-inputs-missingorspent ").repeated(12);
        confirm();
        need(send->shown() == "Not sent" && send->isEnabled() && message().contains("Nothing was sent"), "a refusal stops it where it is, and the button answers already");
        send->movement().hold(400);
        picture(window, "8-refused");
        send->movement().play(1500, QEasingCurve::Linear);
        cost("8A refused", send, [&] { return send->movement().moving(); });
        need(send->shown() == "Review payment…", "then it is the button again");
        // The whole words of the node, one click away.
        need(visible(window, "pgn-wallet-error-details") && !visible(window, "pgn-wallet-error-text"), "the details are proposed, not imposed");
        click(window, "pgn-wallet-error-details");
        need(see<QLabel>(window, "pgn-wallet-error-text")->text() == core.sendError, "whole");
        click(window, "pgn-wallet-error-copy");
        need(QApplication::clipboard()->text() == core.sendError, "and copied whole");
        picture(window, "error-details");
        click(window, "pgn-wallet-error-details");
        need(!visible(window, "pgn-wallet-error-text"), "closed again");
        core.sendError.clear();
        click(window, "pgn-wallet-amount");
        confirm();
        settle(20);
        send->movement().hold(500);
        tab(window, "Balances");
        settle(50);
        need(send->shown() == "Payment sent" && !send->movement().moving(), "behind another page it is at its end at once");
        system->on = false;
        tab(window, "Send");
        fill("4");
        press(Qt::Key_Return);
        until([&] { return QApplication::activeModalWidget(); }, 3000, "the review opens");
        until([&] { return see(*QApplication::activeModalWidget(), "pgn-wallet-review-send")->isEnabled(); }, 5000, "Send opens");
        need(!dynamic_cast<WalletCountdownButton*>(see(*QApplication::activeModalWidget(), "pgn-wallet-review-send"))->movement().moving(), "without animations no contour turns");
        click(*QApplication::activeModalWidget(), "pgn-wallet-review-send");
        need(send->shown() == "Payment sent" && !send->movement().moving(), "without animations: the last image at once");
        system->on = true;

        // ---- 9A. The payment on its way, to its six confirmations -------------------------------------------------
        tab(window, "Balances");
        auto* flow = static_cast<WalletFlowView*>(see(window, "pgn-wallet-flow"));
        qint64 instant = 1'000'000;
        flow->setClock([&] { return instant; });
        const auto at = [&](qint64 after, const char* name) { instant += after; flow->update(); settle(20); if (name) picture(window, name); };
        const auto now = QDateTime::currentSecsSinceEpoch();
        core.entries = {};
        core.immature = 0;
        const auto reward = [&](int confirmations, qint64 amount) {
            core.entries.append(FakeCore::entry("immature", amount, mine, now - confirmations * 540, confirmations, QString::number(0xa000 + core.entries.size(), 16).rightJustified(64, '1')));
            core.immature += amount;
        };
        for (const int confirmations : {12, 38, 63, 99}) reward(confirmations, confirmations % 2 ? 388571400000LL : 85714000000LL);
        panel->resetDisplayedWallet();
        read();
        need(!flow->model().moving(instant), "the first reading moves nothing");
        at(0, "32-at-rest");
        flow->setFocus();
        press(Qt::Key_Left);
        need(QToolTip::text().contains("PGN \u00b7 found") && QToolTip::text().contains("\nCan be spent "), "a reward says its sum, its hour and when it can be spent: " + QToolTip::text().toStdString());
        QToolTip::hideText();
        flow->clearFocus();
        settle(400);
        core.entries.prepend(FakeCore::entry("send", -125000000000LL, otherSpelling(robert), now, 0, QString(64, 'c')));
        core.tip += "+";
        read();
        const auto way = [&] { return flow->model().payments().first(); };
        need(way().isNew && way().step == WalletFlowModel::Step::Sent && flow->model().moving(instant), "it has just left");
        at(420, "9-signed-ring");
        at(520, "9-leaves");
        at(5000, nullptr);
        need(!flow->model().moving(instant), "then it waits for a fact");
        core.relayed = true;
        core.tip += "+";
        read(); // the question about the payment is answered in the same reading
        need(way().step == WalletFlowModel::Step::Seen, "another node has asked for it");
        at(820, "9-seen-goes");
        at(600, "9-seen-lit");
        at(5000, nullptr);
        core.block();
        read();
        need(way().step == WalletFlowModel::Step::InBlock && way().confirmations == 1 && way().confirmedBefore == 0, "in a block");
        at(880, "9-block-closes");
        at(4000, "9-one-confirmation");
        core.block(); // and the reward of 99 is at 101
        read();
        need(way().confirmations == 2 && flow->model().ripe().size() == 1, "one more block; a reward is ripe");
        at(200, "9-second-block");
        at(150, "32-ring-closed");
        at(650, "32-to-the-balance");
        need(flow->model().arrival().has_value(), "it enters the balance");
        at(9000, nullptr);
        core.block(); core.block(); core.block();
        read();
        need(way().confirmations == 5 && way().confirmedBefore == 2, "three blocks between two readings");
        at(420, "9-three-at-once");
        at(9000, nullptr);
        core.block();
        read();
        need(way().step == WalletFlowModel::Step::Settled, "settled");
        at(620, "9-settled-check");
        at(2000, "9-settled");
        at(9000, nullptr);
        drawn("9A picture", flow);
        // A block taken back by the network: the count is right at once, and nothing is celebrated.
        core.entries[0] = [&] { auto one = core.entries[0].toObject(); one.insert("confirmations", 3); return one; }();
        core.tip += "+";
        read();
        need(way().confirmations == 3 && way().step == WalletFlowModel::Step::InBlock, "a reorganisation takes confirmations back");
        at(200, "9-taken-back");
        at(9000, nullptr);
        // Covered: nothing moves, and nothing tells that something changed.
        click(window, "pgn-wallet-hide-amounts");
        core.block();
        read();
        settle(150); // the image that was due
        need(flow->interval() == 0, "covered: no clock");
        { const auto first = still(flow); instant += 300; need(first == still(flow), "covered: the picture is still"); }
        picture(window, "9-covered");
        click(window, "pgn-wallet-hide-amounts");
        // At its real pace, for its cost.
        QElapsedTimer real;
        core.entries = {core.entries[0]};
        { auto one = core.entries[0].toObject(); one.insert("confirmations", 4); core.entries[0] = one; }
        core.immature = 0;
        panel->resetDisplayedWallet();
        real.start();
        flow->setClock([&] { return instant + real.elapsed(); });
        read();
        settle(200);
        need(flow->interval() == 0, "a payment held by its block is still: no clock at all");
        core.block();
        read();
        cost("9A one more block", flow, [&] { return flow->interval() > 0; });

        // ---- 31A. The balance rolls, and says why -----------------------------------------------------------------
        flow->setClock([&] { return instant; });
        auto* balance = see<QLabel>(window, "pgn-wallet-balance-available");
        auto* cause = static_cast<WalletBalanceCause*>(window.findChild<QWidget*>("pgn-wallet-balance-cause"));
        auto* roll = rollOf(balance);
        const auto plain = [&] { return balance->accessibleName(); };
        core.entries = {};
        core.immature = 0;
        reward(100, 388571400000LL);
        panel->resetDisplayedWallet();
        read();
        need(!roll->movement().moving() && !cause->isVisible(), "the first reading of a balance is no event");
        const auto former = plain();
        const auto matured = core.entries[0].toObject().value("blockheight").toInteger();
        core.block();
        read();
        need(plain() != former && roll->movement().moving(), "the new sum is there at once, and its figures roll");
        need(cause->isVisible() && cause->words() == QString("reward matured \u00b7 block %1").arg(matured), "with its reason");
        roll->movement().hold(300);
        cause->movement().finish();
        picture(window, "31-rolls");
        roll->movement().play(620, QEasingCurve::Linear);
        cost("31A figures", balance, [&] { return roll->movement().moving(); });
        picture(window, "31-reason");
        drawn("31A balance", balance);
        settle(6200);
        need(!cause->isVisible(), "after six seconds the reason has gone");
        // A payment to somebody: said with their name; two things at once: counted.
        core.trusted -= 25000015300LL; // with its fee
        core.entries.prepend(FakeCore::entry("send", -25000000000LL, robert, now, 0, QString(64, 'e')));
        core.tip += "+";
        read();
        need(cause->isVisible() && cause->words() == "payment sent to Robert", "a payment is said with the name of the contact");
        core.trusted += 80000000000LL;
        for (const auto* id : {"f", "9"}) core.entries.prepend(FakeCore::entry("receive", 40000000000LL, mine, now, 1, QString(id).repeated(64)));
        core.tip += "+";
        read();
        need(cause->words() == "2 payments received", "two at once are one movement");
        core.trusted += 777;
        core.tip += "+";
        read();
        need(cause->isVisible() && cause->words().isEmpty(), "what the entries do not explain is not explained");
        roll->movement().finish();
        core.trusted += 777;
        click(window, "pgn-wallet-hide-amounts");
        core.tip += "+";
        read();
        need(!roll->movement().moving() && !cause->isVisible(), "covered, nothing moves and nothing is said");
        click(window, "pgn-wallet-hide-amounts");
        need(!roll->movement().moving(), "uncovering is no event");

        // ---- 33A. The six small blocks; 32A. The ring of a reward, in History --------------------------------------
        core.entries = {};
        core.immature = 0;
        reward(63, 85714000000LL);
        core.entries.append(FakeCore::entry("receive", 400000000000LL, mine, now - 60, 0, QString(64, 'a')));
        core.entries.append(FakeCore::entry("send", -125000000000LL, robert, now - 120, 2, QString(64, 'b')));
        core.entries.append(FakeCore::entry("receive", 32500000000LL, mine, now - 9000, 14, QString(64, 'd')));
        panel->resetDisplayedWallet();
        read();
        const auto history = [&] { for (auto* bar : window.findChildren<QTabBar*>()) for (int i = 0; i < bar->count(); ++i) if (bar->isVisible() && bar->tabText(i).startsWith("History")) return clickAt(bar, bar->tabRect(i).center()); };
        history(); // its name counts what arrived
        settle(300);
        auto* table = see<QTableWidget>(window, "pgn-wallet-transactions");
        auto* states = static_cast<WalletDayDelegate*>(table->itemDelegate());
        const int wide = table->columnWidth(4);
        need(!states->movement().moving(), "the first reading of the history moves nothing");
        picture(window, "33-at-rest");
        core.block();
        read();
        need(states->movement().moving() && table->item(0, 4)->text() == "Confirmed \u00b7 1", "one block: one movement for all the lines");
        states->movement().hold(200);
        picture(window, "33-one-block");
        core.block(); core.block(); core.block();
        read();
        states->movement().hold(560);
        picture(window, "33-three-more");
        states->movement().play(1720, QEasingCurve::Linear);
        cost("33A lines", table->viewport(), [&] { return states->movement().moving(); });
        picture(window, "33-after");
        need(table->columnWidth(4) == wide, "the columns do not move when a payment settles");
        core.block(); core.block();
        read();
        states->movement().finish();
        need(table->item(0, 4)->text() == "Confirmed \u00b7 6" && table->columnWidth(4) == wide, "settled");
        core.block();
        read();
        need(states->movement().moving(), "the reward goes on");
        states->movement().finish();
        core.entries = {core.entries[1]};
        core.tip += "+";
        read();
        core.block();
        read();
        need(!states->movement().moving(), "a settled line is calm");
        drawn("33A history", table->viewport());

        // ---- 34A. What has just been earned falls on the bar of its day --------------------------------------------
        constexpr qint64 coin = 10000000000LL;
        auto* page = panel->earnings();
        rewards::RewardStore store;
        int height = 0;
        const QString genesis(64, 'a'), file = home.path() + "/aaaaaaaaaaaaaaaa-rewards.sqlite";
        const auto pay = [&](int daysAgo, rewards::Kind kind, qint64 coins) {
            rewards::BlockRewards block;
            block.height = ++height;
            block.hash = QString::number(height, 16).rightJustified(64, '0');
            block.time = QDateTime(QDate::currentDate().addDays(-daysAgo), QTime(0, 1)).toSecsSinceEpoch();
            block.gold = kind == rewards::Kind::Gold;
            rewards::Award award;
            award.height = height;
            award.block = block.hash;
            award.time = block.time;
            award.kind = kind;
            award.coin = coins;
            award.owner = pgn::wallet::checkAddress(mine, true).script;
            award.request = QString::number(height);
            block.awards.append(award);
            need(store.add(block, 1, {}), "the store takes the block");
        };
        need(store.open(home.path(), genesis, "policy"), "the store of the Explorer");
        for (int day = 12; day >= 0; --day) { pay(day, rewards::Kind::Gold, (20 + day * 7 % 30) * coin); pay(day, rewards::Kind::Audit, 6 * coin); }
        page->source = [&] { return std::pair(file, genesis); };
        tab(window, "Earnings");
        const auto earned = [&] { page->refresh(); until([&] { return !page->reading(); }, 5000, "the blocks are read"); settle(30); };
        earned();
        auto* chart = static_cast<EarningsChart*>(see(window, "pgn-wallet-earnings-chart"));
        auto* today = see<QLabel>(window, "pgn-wallet-earned-today");
        need(!chart->animating() && !rollOf(today)->movement().moving(), "the first reading of the earnings moves nothing");
        picture(window, "34-at-rest");
        settle(1100); // the file tells its last writing to the second
        const auto had = today->text();
        pay(0, rewards::Kind::Gold, 38 * coin);
        earned();
        need(chart->animating() && today->text() != had && rollOf(today)->movement().moving(), "a new reward: its piece falls, and today's sum is there already");
        chart->movement().hold(480);
        rollOf(today)->movement().hold(200);
        picture(window, "34-falls");
        chart->movement().hold(1000);
        rollOf(today)->movement().finish();
        picture(window, "34-lands");
        chart->movement().hold(1700);
        picture(window, "34-melts");
        drawn("34A bars", chart, chart->moving());
        chart->movement().play(EarningsChart::LandMs, QEasingCurve::Linear);
        cost("34A bars", chart, [&] { return chart->animating(); });
        { Paints again(chart); earned(); page->refresh(); settle(100); need(again.count == 0, "read again with nothing new: not one picture"); }
        click(window, "pgn-wallet-earned-step-1");
        need(!chart->animating(), "another step of time is no event");
        click(window, "pgn-wallet-earned-step-0");
        tab(window, "Balances");
        settle(1100);
        pay(0, rewards::Kind::Audit, 3 * coin);
        earned();
        tab(window, "Earnings");
        need(!chart->animating(), "behind another page nothing falls, then or later");

        // ---- 35A. The amount asked fills -------------------------------------------------------------------------
        tab(window, "Receive");
        settle(200);
        core.entries = {};
        panel->resetDisplayedWallet();
        read();
        const auto ask = [&](const char* amount, const char* why) { click(window, "pgn-wallet-ask-amount"); type(amount); click(window, "pgn-wallet-ask-note"); type(why); click(window, "pgn-wallet-copy-link"); settle(50); };
        ask("40", "for the graphics card");
        auto* asked = see<QTableWidget>(window, "pgn-wallet-requests");
        auto* amounts = static_cast<WalletRequestDelegate*>(asked->itemDelegate());
        need(asked->rowCount() == 1 && !amounts->movement().moving(), "a new request is no event");
        picture(window, "35-waiting");
        const auto came = [&](qint64 sum, int confirmations, QChar id) { core.entries.append(FakeCore::entry("receive", sum, mine, QDateTime::currentSecsSinceEpoch() + 1, confirmations, QString(64, id))); core.tip += "+"; read(); };
        came(40 * coin, 0, '4');
        need(amounts->movement().moving(), "the coins are seen: it fills");
        amounts->movement().hold(420);
        picture(window, "35-fills");
        amounts->movement().finish();
        picture(window, "35-arrived");
        core.block();
        read();
        need(amounts->movement().moving(), "a block has them: it turns");
        amounts->movement().hold(350);
        picture(window, "35-turns");
        amounts->movement().play(1400, QEasingCurve::Linear);
        cost("35A requests", asked->viewport(), [&] { return amounts->movement().moving(); });
        ask("100", "half now, half later");
        need(asked->rowCount() == 2 && !amounts->movement().moving(), "nor is another one");
        came(50 * coin, 1, '5');
        amounts->movement().finish();
        picture(window, "35-in-a-block");
        core.tip += "+";
        read();
        need(!amounts->movement().moving(), "the same again is no event");
        drawn("35A requests", asked->viewport());

        // ---- 36A. A contact, or an address that looks like one ----------------------------------------------------
        tab(window, "Send");
        settle(200);
        QApplication::setCursorFlashTime(0); // the caret of the field blinks by itself: it is not counted here
        auto* payee = static_cast<WalletAddressEdit*>(see(window, "pgn-wallet-recipient"));
        const auto paste = [&](const QString& address) { payee->clear(); payee->setFocus(); QApplication::clipboard()->setText(address); payee->paste(); settle(30); };
        const auto body = robert.mid(6), twin = address(77, body.first(3).toLatin1(), body.last(3).toLatin1());
        paste(stranger);
        need(payee->kind() == WalletAddressEdit::Kind::Plain && !payee->movement().moving(), "an ordinary address: nothing goes round it");
        paste(robert);
        need(payee->kind() == WalletAddressEdit::Kind::Known && payee->movement().moving(), "Robert is recognised");
        payee->movement().hold(330);
        picture(window, "36-contact");
        payee->movement().play(WalletAddressEdit::KnownMs, QEasingCurve::Linear);
        cost("36A contact", payee, [&] { return payee->movement().moving(); });
        paste(twin);
        need(payee->kind() == WalletAddressEdit::Kind::Twin && payee->movement().moving() && !payee->different().isEmpty(), "an address made to look like Robert's");
        for (const int at : payee->different()) need(twin[at] != robert[at], "only the letters that differ are lit");
        qsizetype others = 0;
        for (qsizetype i = 0; i < twin.size(); ++i) others += twin[i] != robert[i];
        need(others == payee->different().size(), "and all of them");
        need(see<QLabel>(window, "pgn-wallet-recipient-state")->text().contains(robert), "the known address is under it, whole");
        payee->movement().hold(200 + 130 * int(others) / 2);
        picture(window, "36-look-alike");
        payee->movement().play(400, QEasingCurve::Linear);
        cost("36A look-alike", payee, [&] { return payee->movement().moving(); });
        picture(window, "36-look-alike-stays");
        drawn("36A field", payee);

        // ---- 37A. The padlock moves when the wallet has answered; the copy and its check ----------------------------
        auto* chip = static_cast<WalletLockChip*>(see(window, "pgn-wallet-protection"));
        core.locked = true;
        panel->resetDisplayedWallet();
        read();
        need(chip->text() == "Locked" && !chip->movement().moving(), "the first reading of the lock is no event");
        picture(window, "37-locked");
        core.locked = false;
        core.unlocked = true;
        need(chip->text() == "Locked" && !chip->movement().moving(), "before the answer the padlock is closed");
        read();
        need(chip->text() == "Unlocked" && chip->movement().moving(), "the wallet says that it is open: the padlock opens");
        chip->movement().hold(170);
        picture(window, "37-opens");
        chip->movement().play(WalletLockChip::OpenMs);
        cost("37A padlock", chip, [&] { return chip->movement().moving(); });
        picture(window, "37-unlocked");
        core.unlocked = false;
        core.locked = true;
        read();
        need(chip->movement().moving() && chip->text() == "Locked", "and closes");
        core.locked = false;
        std::function<void(QJsonValue, QString)> copied;
        WalletBackupService service;
        service.chain = "test";
        service.read = [](const QString&, auto reply) { reply(QJsonObject{{"private_keys_enabled", true}}, {}); };
        service.save = [&](const QString&, const QString&, auto reply) { copied = reply; };
        service.choose = [&](QWidget*, const QString&) { return home.path() + "/copy.dat"; };
        auto* backup = new WalletBackupDialog(service, "PGN", &window);
        backup->show();
        settle(80);
        auto* copy = static_cast<WalletCopyPicture*>(see(*backup, "pgn-wallet-backup-picture"));
        need(!copy->movement().moving(), "nothing is copied yet");
        click(*backup, "pgn-wallet-backup-save");
        need(copy->shown() == WalletCopyPicture::State::Writing && copy->movement().moving(), "PGN Core has been asked: the lines leave");
        copy->movement().hold(480);
        picture(window, "37-copy");
        copy->movement().finish();
        settle(300);
        need(copy->shown() == WalletCopyPicture::State::Writing, "no check before the answer");
        copied(QJsonObject{{"file", home.path() + "/copy.dat"}, {"size", 98304}}, {});
        need(copy->shown() == WalletCopyPicture::State::Saved && copy->movement().moving(), "the copy was read again: the check");
        copy->movement().hold(200);
        picture(window, "37-check");
        copy->movement().play(WalletCopyPicture::CheckMs, QEasingCurve::Linear);
        cost("37A copy", copy, [&] { return copy->movement().moving(); });
        drawn("37A copy", copy);
        picture(window, "37-copy-saved");
        backup->close();

        // ---- 38A. The export: the pages read, then one check --------------------------------------------------------
        core.entries = {};
        for (int i = 0; i < 730; ++i) core.entries.append(FakeCore::entry("receive", coin, mine, now - i * 700, 300 + i, QString::number(0xb0000 + i, 16).rightJustified(64, '2')));
        core.tip += "+";
        panel->resetDisplayedWallet();
        read();
        history();
        settle(200);
        auto* card = static_cast<WalletExportCard*>(window.findChild<QWidget*>("pgn-wallet-export-card"));
        need(card && !card->isVisible(), "no card before an export");
        panel->chooseExport = [&] { return home.path() + "/history.csv"; };
        click(window, "pgn-wallet-history-export");
        until([&] { return card->isVisible() && card->words().endsWith("exported"); }, 5000, "the file is written");
        need(card->words() == "730 entries exported" && QFileInfo::exists(home.path() + "/history.csv"), "the check comes with the file on the disk");
        card->movement().hold(210);
        picture(window, "38-saved");
        card->movement().play(WalletExportCard::StepMs);
        cost("38A card", card, [&] { return card->movement().moving(); });
        picture(window, "38-after");
        drawn("38A card", card);
        until([&] { return !card->isVisible(); }, 8000, "the card goes away by itself");
        panel->chooseExport = [&] { return home.path() + "/no such folder/history.csv"; };
        click(window, "pgn-wallet-history-export");
        until([&] { return card->isVisible() && card->words() == "Not exported"; }, 5000, "a file that can't be written is not checked");
        picture(window, "38-refused");
        // The pages, one by one, as a slower node gives them.
        card->forget();
        for (const int read : {200, 400, 600}) { card->page(read); card->movement().finish(); }
        card->movement().play(WalletExportCard::StepMs);
        card->movement().hold(140);
        picture(window, "38-pages");
        card->forget();

        // ---- 39A. A command and its answer --------------------------------------------------------------------------
        WalletConsoleView::Reply reply;
        WalletConsoleView console([&](QString, QByteArray, bool, auto done) { reply = std::move(done); });
        console.resize(1000, 560);
        console.show();
        settle(100);
        auto* output = see<QTreeWidget>(console, "pgn-console-output");
        auto* lines = static_cast<ConsoleOutputDelegate*>(output->itemDelegate());
        const auto shot = [&](const char* name) { if (!folder.isEmpty()) console.grab().save(QString("%1/%2-%3.png").arg(folder).arg(++pictures, 2, 10, QChar('0')).arg(name)); };
        need(!lines->movement().moving(), "nothing runs when the console opens");
        see<QLineEdit>(console, "pgn-console-method")->setText("getblockchaininfo");
        console.execute();
        need(lines->movement().moving() && reply, "the command has left");
        lines->movement().finish();
        settle(50);
        { Paints waiting(output->viewport()); settle(700); need(waiting.count == 0, "it waits without turning"); }
        shot("39-waits");
        reply("{\"result\":{\"chain\":\"test\",\"blocks\":977,\"headers\":977,\"verificationprogress\":1,\"warnings\":\"\"},\"error\":null,\"id\":\"1\"}", {});
        need(lines->movement().moving() && output->topLevelItem(output->topLevelItemCount() - 1)->childCount() == 5, "the whole answer is there, and unfolds");
        lines->movement().hold(420);
        shot("39-unfolds");
        lines->movement().play(ConsoleOutputDelegate::BackMs + ConsoleOutputDelegate::Rows * ConsoleOutputDelegate::NextRowMs, QEasingCurve::Linear);
        cost("39A answer", output->viewport(), [&] { return lines->movement().moving(); });
        shot("39-after");
        drawn("39A output", output->viewport());
        see<QLineEdit>(console, "pgn-console-method")->setText("getblokcount");
        console.execute();
        reply({}, "Core RPC error (-32601): Method not found");
        lines->movement().hold(330);
        shot("39-error");
        lines->movement().finish();
        console.hide();
        console.execute();
        need(!lines->movement().moving(), "behind another page nothing runs");

        // ---- 40A. An address is found -------------------------------------------------------------------------------
        QWidget found;
        found.resize(900, 170);
        auto* stack = new QVBoxLayout(&found);
        auto* chance = new VanityChanceBar;
        chance->setObjectName("pgn-vanity-chance");
        chance->setRange(0, 1000);
        chance->setFormat("%p% chance so far");
        chance->setFixedHeight(22);
        chance->setStyleSheet("QProgressBar{background:#0d303a;color:#e3ffff;border:1px solid #2b6570;border-radius:5px;text-align:center;font-size:12px;font-weight:600;}QProgressBar::chunk{background:#207d73;border-radius:4px;}");
        stack->addWidget(chance);
        auto* addresses = walletTable({"", "Address", "Pattern"}, {});
        auto* letters = new VanityAddressDelegate(addresses);
        addresses->setItemDelegateForColumn(1, letters);
        addresses->setColumnWidth(1, 520);
        addresses->setRowCount(1);
        const QString made = "tpgn1qalex7v2m5x9d4h6t0r8s2w5y7u9p3a6e4c1z0j";
        auto* item = new QTableWidgetItem(made);
        item->setData(VanityAddressDelegate::FixedLength, 6);
        item->setData(VanityAddressDelegate::StartLength, 4);
        item->setData(VanityAddressDelegate::EndLength, 0);
        addresses->setItem(0, 1, item);
        addresses->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
        addresses->setColumnWidth(1, 520);
        stack->addWidget(addresses);
        found.show();
        settle(80);
        const auto look = [&](const char* name) { if (!folder.isEmpty()) found.grab().save(QString("%1/%2-%3.png").arg(folder).arg(++pictures, 2, 10, QChar('0')).arg(name)); };
        chance->glide(210);
        chance->movement().finish();
        chance->glide(450);
        need(chance->value() == 450 && chance->text().startsWith("45%") && chance->movement().moving(), "the number is the measure, at once");
        chance->movement().hold(100);
        look("40-chance");
        chance->glide(0);
        need(!chance->movement().moving(), "another search starts from nothing, at once");
        const auto calm = still(addresses->viewport());
        letters->light(made);
        need(letters->movement().moving(), "found: the letters light");
        letters->movement().hold(420);
        look("40-letters");
        letters->movement().play(1380, QEasingCurve::Linear);
        cost("40A letters", addresses->viewport(), [&] { return letters->movement().moving(); });
        look("40-after");
        need(calm == still(addresses->viewport()), "then the table is what it always was");
        letters->light("tpgn1another");
        need(!letters->movement().moving(), "an address that is not on screen lights nothing");
        drawn("40A table", addresses->viewport());

        // ---- The small gestures -------------------------------------------------------------------------------------
        const auto outline = [](QWidget* on) -> WalletOutline* {
            for (auto* child : on->children()) if (auto* one = dynamic_cast<WalletOutline*>(child)) return one;
            return nullptr;
        };
        tab(window, "Receive");
        auto* mineNow = see(window, "pgn-wallet-receiving-address");
        need(!outline(mineNow->parentWidget()), "an address that was there is not outlined");
        core.made = address(91);
        click(window, "pgn-wallet-create-address");
        need(outline(mineNow->parentWidget())->movement().moving(), "a new address: outlined when the wallet has given it");
        outline(mineNow->parentWidget())->movement().hold(300);
        picture(window, "05-new-address");
        outline(mineNow->parentWidget())->movement().play(WalletOutline::CloseMs, QEasingCurve::Linear);
        cost("new address", mineNow->parentWidget(), [&] { return outline(mineNow->parentWidget())->movement().moving(); });
        need(!outline(mineNow->parentWidget())->isVisible(), "and the outline is gone");
        tab(window, "Contacts");
        click(window, "pgn-contacts-add");
        type("Zoe");
        press(Qt::Key_Tab);
        type(stranger);
        press(Qt::Key_Return);
        auto* people = see<QTableWidget>(window, "pgn-contacts-table");
        until([&] { return outline(people->viewport()) && outline(people->viewport())->movement().moving(); }, 2000, "a contact saved: its row is outlined");
        auto* round = outline(people->viewport());
        need(round->geometry().contains(people->visualItemRect(people->item(people->currentRow(), 0)).center()) && people->item(people->currentRow(), 0)->text() == "Zoe" && round->height() < 60, "its own row, and no other");
        round->movement().hold(300);
        picture(window, "05-contact-added");
        round->movement().finish();
        tab(window, "Send");
        paste(robert);
        auto* total = see<QLabel>(window, "pgn-wallet-send-total");
        auto* amount = see<QLineEdit>(window, "pgn-wallet-amount");
        amount->setFocus();
        type("3");
        until([&] { return total->text().startsWith("3."); }, 3000, "the wallet tells the fee");
        until([&] { return !rollOf(total)->movement().moving(); }, 2000, "the figures come to rest");
        type("5");
        until([&] { return total->text().startsWith("35."); }, 3000, "and again");
        need(rollOf(total)->movement().moving(), "the total turns to its new figures, which are already there");
        need(!rollOf(see<QLabel>(window, "pgn-wallet-send-fee"))->movement().moving(), "the fee is the same: it does not move");
        rollOf(total)->movement().hold(120);
        picture(window, "05-total");
        amount->clear();
        amount->setFocus();
        type("x");
        until([&] { return total->text() == QString(QChar(0x2014)); }, 1000, "no amount: no total");
        need(!rollOf(total)->movement().moving(), "and the figure that was turning is gone at once");

        // A signature: nothing before the wallet's answer, a contour that closes, or one that stops.
        std::function<void(QJsonValue, QString)> verdict;
        WalletMessageDialog proof([&](const QString&, const QJsonArray&, auto reply) { verdict = reply; }, {}, true, nullptr);
        proof.show();
        settle(60);
        see<QLineEdit>(proof, "pgn-wallet-check-address")->setText(robert);
        see<QPlainTextEdit>(proof, "pgn-wallet-check-text")->setPlainText("hello");
        auto* signature = see<QLineEdit>(proof, "pgn-wallet-check-signature");
        signature->setText("c2lnbmF0dXJl");
        for (const bool good : {true, false}) {
            verdict = {};
            click(proof, "pgn-wallet-check-go");
            need(verdict && !outline(signature)->movement().moving(), "no verdict before the answer");
            verdict(good, {});
            need(outline(signature)->movement().moving() && outline(signature)->wrong() == !good, good ? "a good signature: the contour closes" : "a false one: it stops");
            outline(signature)->movement().finish();
        }
        verdict = {};
        click(proof, "pgn-wallet-check-go");
        verdict({}, "Core RPC error (-28): Loading");
        need(!outline(signature)->movement().moving(), "no verdict: nothing is drawn");
        proof.hide(); // it stands in front of the window

        // ---- Without animations, or with the amounts hidden: the last image at once, everywhere ----------------------
        for (const bool covered : {false, true}) {
            const std::string how = covered ? "amounts hidden: " : "no animations: ";
            system->on = covered;
            walletAmountsHidden() = covered;
            paste(stranger);
            paste(robert);
            need(payee->kind() == WalletAddressEdit::Kind::Known && !payee->movement().moving(), how + "a contact");
            paste(twin);
            need(payee->kind() == WalletAddressEdit::Kind::Twin && !payee->movement().moving() && !payee->different().isEmpty(), how + "a look-alike, still told");
            chip->tell(WalletLockChip::Lock::Closed);
            chip->tell(WalletLockChip::Lock::Open);
            need(!chip->movement().moving(), how + "the padlock");
            WalletCopyPicture copies;
            copies.show();
            copies.tell(WalletCopyPicture::State::Writing);
            copies.tell(WalletCopyPicture::State::Saved);
            need(!copies.movement().moving() && copies.shown() == WalletCopyPicture::State::Saved, how + "the backup");
            tab(window, "History");
            card->page(10);
            card->saved("history.csv");
            need(card->isVisible() && !card->movement().moving(), how + "the export is told, still");
            card->forget();
            console.show();
            settle(50);
            console.execute();
            need(!lines->movement().moving(), how + "a command");
            reply("{\"result\":7,\"error\":null,\"id\":\"1\"}", {});
            need(!lines->movement().moving(), how + "its answer");
            console.hide();
            letters->light(made);
            chance->glide(0);
            chance->glide(300);
            need(!letters->movement().moving() && !chance->movement().moving() && chance->value() == 300, how + "an address found");
            tab(window, "Receive");
            outline(mineNow->parentWidget())->close();
            need(mineNow->isVisible() && !outline(mineNow->parentWidget())->movement().moving() && !outline(mineNow->parentWidget())->isVisible(), how + "the outlines");
            walletAmountsHidden() = false;
            system->on = true;
            tab(window, "Send");
        }
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (after " << checks << " checks)\n";
        try { picture(window, "FAILED"); } catch (...) {}
        std::cerr.flush();
        std::_Exit(1);
    }
    std::cout << "PASS " << checks << " checks: the gestures of the wallet" << std::endl;
}
