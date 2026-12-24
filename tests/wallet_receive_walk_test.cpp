// Asking to be paid, as people do it: an amount, a reason, a link sent in a message, and the moment the coins arrive.
// The link is then pasted in Send, like the person who pays would. Real clicks and keys, no Core, no key.
// Usage: pgn-wallet-receive-walk [folder for the pictures]
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "wallet/payment_journal.h"
#include "wallet/payment_link.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <QMainWindow>
#include <QTemporaryDir>
using namespace human;
using namespace pgn::ui;
using namespace pgn::wallet;

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir home;
    qputenv("PGN_HORIZON_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    if (argc > 1) { folder = QString::fromLocal8Bit(argv[1]); QDir().mkpath(folder); }
    const auto mine = address(60), other = address(61);
    FakeCore core;
    core.spell = [](const QString& address) { return otherSpelling(address); };
    QMainWindow window;
    const auto text = [&](const char* name) { return visible(window, name) ? see<QLabel>(window, name)->text() : QString(); };
    const auto field = [&](const char* name) { return see<QLineEdit>(window, name); };
    const auto cell = [&](int row, int column) { return see<QTableWidget>(window, "pgn-wallet-requests")->item(row, column)->text(); };
    const auto report = [](const char* walk) { std::cout << "WALK " << walk << ": " << std::exchange(clicks, 0) << " clicks, " << std::exchange(keys, 0) << " keys\n"; };
    try {
        // The link itself.
        const auto link = paymentLinkText({mine, 25000000000LL, QString::fromUtf8("Pain & café = 2 €")});
        const auto back = readPaymentLink(" " + link + " ");
        need(link.startsWith("pgn:" + mine + "?amount=2.5&message=") && back && back->address == mine && back->amount == 25000000000LL && back->message == QString::fromUtf8("Pain & café = 2 €"), "a link gives back what it was made of");
        need(readPaymentLink("PGN:" + mine)->address == mine && readPaymentLink("pgn:" + mine + "?other=1").has_value(), "capitals and unknown words are accepted");
        for (const auto& bad : {"pgn:" + mine + "?req-later=1", "pgn:" + mine + "?amount=1,5", "pgn:" + mine + "?amount=-1", "pgn:" + mine + "?amount=1&amount=9"}) need(!readPaymentLink(bad), "refused whole: " + bad.toStdString());
        // Which coins answer which request.
        const auto now = QDateTime::currentDateTime();
        const auto seconds = now.toSecsSinceEpoch();
        const QList<PaymentRequest> two{{2, mine, 30, {}, now}, {1, mine, 20, {}, now.addSecs(-60)}};
        auto states = requestStates(two, {{otherSpelling(mine), 20, seconds + 5, 1}});
        need(states[1].paid && states[1].settled && !states[0].paid, "the oldest request is paid first, and coins count once");
        states = requestStates(two, {{mine, 12, seconds, 1}, {mine, 9, seconds + 9, 0}, {other, 90, seconds, 1}});
        need(states[1].paid && !states[1].settled && states[1].received == 21 && states[0].received == 0, "two payments make one, the second still on its way");
        need(!requestStates(two, {{mine, 90, seconds - 9000, 5}})[1].paid, "older coins pay nothing");
        const QList<PaymentRequest> again{{3, mine, 5, {}, now, {"old:0"}}};
        need(!requestStates(again, {{mine, 5, seconds - 3600, 3, "old:0"}})[0].received && requestStates(again, {{mine, 5, seconds - 3600, 3, "old:0"}, {mine, 5, seconds - 600, 1, "new:0"}})[0].paid, "coins that were already there pay nothing, new ones in an early block do");
        need(!requestStates(again, {{mine, 5, seconds - 60, 0, "late:0", seconds - 60}})[0].received && !requestStates(again, {{mine, 5, seconds, -1, "gone:0"}})[0].received, "nor those this computer knew before, nor those that will never come");
        need(requestStates(again, {{mine, 5, seconds, 1, "new:0"}})[0].probable && !requestStates(again, {{mine, 5, seconds, 1, "new:0", seconds}})[0].probable, "a wallet that does not tell when it first saw them leaves a doubt");

        core.addresses = {QJsonObject{{"address", mine}, {"label", "Savings"}, {"amount", 0}, {"txids", QJsonArray{}}}};
        NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
        auto* panel = new WalletAccountPanel(core.request(), [] { return true; }, &hub, true, false, nullptr);
        window.setCentralWidget(panel);
        window.resize(1440, 740);
        window.show();
        window.activateWindow();
        const auto read = [&] { core.tip += "+"; panel->refreshWallet(); settle(80); };
        core.entries = {FakeCore::entry("receive", 25000000000LL, otherSpelling(mine), QDateTime::currentSecsSinceEpoch() - 3600, 3, QString(64, '9'))}; // the very sum asked below, an hour before
        read();

        // 1. The first time.
        tab(window, "Receive");
        click(window, "pgn-wallet-list-requests");
        need(text("pgn-wallet-addresses-empty").contains("No request yet"), "an empty list says what to do");
        picture(window, "no-request");

        // 2. Every day, with the keys.
        click(window, "pgn-wallet-ask-amount");
        type("2.5");
        press(Qt::Key_Tab);
        type("Bread for Sunday");
        press(Qt::Key_Return);
        settle();
        const auto copied = QApplication::clipboard()->text();
        need(copied == paymentLinkText({mine, 25000000000LL, "Bread for Sunday"}) && cell(0, 1) == "Bread for Sunday" && cell(0, 3) == "Waiting", "one press copies the link and keeps the request, and the same sum received an hour ago does not pay it");
        picture(window, "request-waiting");
        report("asking");
        core.entries.prepend(FakeCore::entry("receive", 10000000000LL, otherSpelling(mine), QDateTime::currentSecsSinceEpoch(), 0, QString(64, 'a')));
        read();
        need(cell(0, 3) == "1 arrived so far", "a part of it is said");
        core.entries.prepend(FakeCore::entry("receive", 15000000000LL, otherSpelling(mine), QDateTime::currentSecsSinceEpoch(), 0, QString(64, 'b')));
        read();
        need(cell(0, 3) == "Arrived, not in a block yet" && text("pgn-wallet-ask-state").startsWith("2.5 tPGN arrived for Bread for Sunday, not in a block yet") && !text("pgn-wallet-ask-state").contains("received"), "the last coins arrive: it is said at once, and that they are not certain");
        picture(window, "request-on-its-way");
        for (int i = 0; i < 2; ++i) { auto one = core.entries[i].toObject(); one.insert("confirmations", 1); core.entries[i] = one; }
        read();
        need(cell(0, 3).startsWith("\u2713 Received") && text("pgn-wallet-ask-state").contains("2.5 tPGN received for Bread for Sunday"), "received, once in a block");
        QMetaObject::invokeMethod(window.findChild<QPushButton*>("pgn-wallet-hide-amounts"), "click");
        need(!text("pgn-wallet-ask-state").contains("2.5"), "covering the sums covers this one too");
        QMetaObject::invokeMethod(window.findChild<QPushButton*>("pgn-wallet-hide-amounts"), "click");
        need(text("pgn-wallet-ask-state").contains("2.5 tPGN received"), "and shows it again");
        picture(window, "request-received");

        // 3. Clumsy hands.
        click(window, "pgn-wallet-ask-amount");
        type("1,000");
        click(window, "pgn-wallet-copy-link");
        need(text("pgn-wallet-ask-state").contains("not right") && see<QTableWidget>(window, "pgn-wallet-requests")->rowCount() == 1, "an amount nobody can be sure of makes no link");
        press(Qt::Key_A, Qt::ControlModifier);
        press(Qt::Key_Delete);
        click(window, "pgn-wallet-copy-link");
        need(QApplication::clipboard()->text() == "pgn:" + mine && cell(0, 2) == "Any", "any amount can be asked");
        click(window, "pgn-wallet-request-forget");
        need(see<QTableWidget>(window, "pgn-wallet-requests")->rowCount() == 1, "a request can be taken off the list");
        report("clumsy hands");

        // Proving that an address is mine, then checking it as the other person would.
        const auto dialog = [] { return QApplication::activeModalWidget(); };
        click(window, "pgn-wallet-sign-message");
        settle();
        need(dialog() && see<QLineEdit>(*dialog(), "pgn-wallet-sign-address")->text() == mine, "the address on screen is the one that signs");
        click(*dialog(), "pgn-wallet-sign-go");
        need(see<QLabel>(*dialog(), "pgn-wallet-sign-answer")->text().contains("Write the message"), "an empty text is not signed");
        click(*dialog(), "pgn-wallet-sign-text");
        type("PGN/SOCIAL/ACCESS/1");
        click(*dialog(), "pgn-wallet-sign-go");
        need(see<QLabel>(*dialog(), "pgn-wallet-sign-answer")->text().contains("never signed by hand") && see<QLineEdit>(*dialog(), "pgn-wallet-sign-signature")->text().isEmpty(), "a text that could speak in my name in the chat is refused");
        click(*dialog(), "pgn-wallet-sign-text");
        press(Qt::Key_A, Qt::ControlModifier);
        type("PGN node load 00ff");
        click(*dialog(), "pgn-wallet-sign-go");
        need(see<QLabel>(*dialog(), "pgn-wallet-sign-answer")->text().contains("never signed by hand"), "nor a load announced in my name");
        click(*dialog(), "pgn-wallet-sign-text");
        press(Qt::Key_A, Qt::ControlModifier);
        type("This address is mine, 24 December");
        click(*dialog(), "pgn-wallet-sign-go");
        settle();
        const auto signature = see<QLineEdit>(*dialog(), "pgn-wallet-sign-signature")->text();
        need(!signature.isEmpty() && visible(*dialog(), "pgn-wallet-sign-copy"), "signed");
        picture(*dialog(), "message-signed");
        clickAt(dialog()->findChild<QTabBar*>(), dialog()->findChild<QTabBar*>()->tabRect(1).center());
        for (const auto& [name, words] : {std::pair("pgn-wallet-check-address", mine), std::pair("pgn-wallet-check-text", QString("This address is mine, 24 December")), std::pair("pgn-wallet-check-signature", signature)}) { click(*dialog(), name); type(words); }
        click(*dialog(), "pgn-wallet-check-go");
        settle();
        need(see<QLabel>(*dialog(), "pgn-wallet-check-answer")->text().contains("Signed by the owner"), "the other person can check it");
        picture(*dialog(), "message-checked");
        click(*dialog(), "pgn-wallet-check-text");
        type("!");
        need(see<QLabel>(*dialog(), "pgn-wallet-check-answer")->text().isEmpty(), "a changed text takes the answer away");
        click(*dialog(), "pgn-wallet-check-go");
        settle();
        need(see<QLabel>(*dialog(), "pgn-wallet-check-answer")->text().contains("NOT"), "and is not the one signed");
        dialog()->close();
        settle();
        report("signing");

        // 4. The one who pays.
        tab(window, "Send");
        click(window, "pgn-wallet-recipient");
        QApplication::clipboard()->setText(copied);
        press(Qt::Key_V, Qt::ControlModifier);
        settle();
        need(field("pgn-wallet-recipient")->text() == mine && field("pgn-wallet-amount")->text() == "2.5" && field("pgn-wallet-send-note")->text() == "Bread for Sunday", "the link pasted in Send fills the address, the amount and the note");
        need(!QApplication::activeModalWidget() && core.sent.isEmpty(), "and nothing more happens by itself");
        picture(window, "link-pasted");
        click(window, "pgn-wallet-amount");
        press(Qt::Key_A, Qt::ControlModifier);
        type("3");
        click(window, "pgn-wallet-recipient");
        press(Qt::Key_A, Qt::ControlModifier);
        press(Qt::Key_V, Qt::ControlModifier);
        settle();
        need(field("pgn-wallet-amount")->text() == "2.5" && text("pgn-wallet-send-message").contains("changed the amount from 3 to 2.5"), "a link that replaces an amount already typed says so");
        picture(window, "link-changes-amount");
        click(window, "pgn-wallet-recipient");
        press(Qt::Key_A, Qt::ControlModifier);
        QApplication::clipboard()->setText("pgn:" + mine + "?req-later=1");
        press(Qt::Key_V, Qt::ControlModifier);
        need(text("pgn-wallet-recipient-state").contains("can't be read"), "a link this version does not understand is refused, and said");
        report("paying a link");
        // Max was meant for somebody else; the next link asks for no amount.
        click(window, "pgn-wallet-recipient");
        press(Qt::Key_A, Qt::ControlModifier);
        type(other);
        click(window, "pgn-wallet-max");
        settle(300);
        need(!field("pgn-wallet-amount")->text().isEmpty(), "Max is there");
        click(window, "pgn-wallet-recipient");
        press(Qt::Key_A, Qt::ControlModifier);
        QApplication::clipboard()->setText("pgn:" + mine);
        press(Qt::Key_V, Qt::ControlModifier);
        settle();
        need(field("pgn-wallet-recipient")->text() == mine && field("pgn-wallet-amount")->text().isEmpty() && !see<QPushButton>(window, "pgn-wallet-max")->isChecked() && text("pgn-wallet-send-message").contains("asks for no amount"), "a link without an amount does not take the whole balance");
        // What has arrived is not read yet: nothing can be promised.
        core.silence = "listtransactions";
        panel->resetDisplayedWallet();
        read();
        tab(window, "Receive");
        const auto kept = PaymentJournal::shared(true).requests().size();
        click(window, "pgn-wallet-copy-link");
        need(PaymentJournal::shared(true).requests().size() == kept && text("pgn-wallet-ask-state").contains("still reading"), "no request is kept before the history is read");
        core.silence.clear();
        panel->resetDisplayedWallet();
        read();

        // 5. A great many, and small windows.
        auto& journal = PaymentJournal::shared(true);
        for (int i = 0; i < 300; ++i) journal.keepRequest({0, mine, 10000000000LL * (i + 1), QString("Order %1 with a long reason that does not fit in a small window at all").arg(i), now.addSecs(-i)});
        read();
        tab(window, "Receive");
        for (const auto size : {QSize(960, 555), QSize(1280, 640), QSize(1920, 920)}) {
            window.resize(size);
            settle(80);
            if (window.width() > size.width() || window.height() > size.height()) std::cout << "CUT needs " << window.width() << "x" << window.height() << " in " << size.width() << "x" << size.height() << "\n";
            picture(window, QString("many-%1").arg(size.width()));
        }
        // 6. Another wallet does not show these requests.
        FakeMining mining;
        panel->selectProvider(mining.request(), [] { return true; }, true);
        settle(120);
        tab(window, "Receive");
        click(window, "pgn-wallet-list-requests");
        need(see<QTableWidget>(window, "pgn-wallet-requests")->rowCount() == 0, "the requests of one wallet stay with it");
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (after " << checks << " checks)\n";
        try { picture(window, "FAILED"); } catch (...) {}
        std::cerr.flush();
        std::_Exit(1);
    }
    std::cout << "PASS " << checks << " checks: asking to be paid" << std::endl;
}
