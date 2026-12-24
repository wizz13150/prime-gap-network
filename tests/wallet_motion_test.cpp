// The gestures of the Wallet: each one starts from a fact, never from the first reading; none runs behind another page,
// without the animations of the system or while the sums are covered; the last image is the exact one. The cost of each
// is measured: how many times it paints, how long an image takes, and that nothing paints once it is over.
// Usage: pgn-wallet-motion-test [folder for the pictures]
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "ui/wallet_motion.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <QMainWindow>
#include <QProxyStyle>
#include <QTemporaryDir>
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
void drawn(const char* what, QWidget* widget)
{
    QImage canvas(widget->size(), QImage::Format_ARGB32_Premultiplied);
    QElapsedTimer clock;
    clock.start();
    for (int i = 0; i < 60; ++i) widget->render(&canvas);
    const double each = double(clock.nsecsElapsed()) / 60e6;
    std::cout << "DRAWN " << what << " in " << each << " ms, " << widget->width() << "x" << widget->height() << "\n";
    need(each < 4, std::string("less than 4 ms: ") + what);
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
        // MORE
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (after " << checks << " checks)\n";
        try { picture(window, "FAILED"); } catch (...) {}
        std::cerr.flush();
        std::_Exit(1);
    }
    std::cout << "PASS " << checks << " checks: the gestures of the wallet" << std::endl;
}
