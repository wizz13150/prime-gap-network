// Sending as people do it: six walks (first time, every day, clumsy hands, the unexpected, a great many, with the older
// functions), played with real clicks and keys in the real page, one picture for each step.
// Usage: pgn-wallet-send-walk [folder for the pictures]
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "ui/wallet_send_page.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <QMainWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
using namespace human;
using namespace pgn::ui;
using pgn::wallet::AddressBook;

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir home;
    qputenv("PGN_HORIZON_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    if (argc > 1) { folder = QString::fromLocal8Bit(argv[1]); QDir().mkpath(folder); }
    const auto robert = address(1), dejan = address(2), stranger = address(4);
    FakeCore core;
    core.spell = [](const QString& address) { return otherSpelling(address); };
    core.addresses = {QJsonObject{{"address", address(60)}, {"label", "Savings"}, {"amount", 0}, {"txids", QJsonArray{}}}};
    const auto report = [](const char* walk) { std::cout << "WALK " << walk << ": " << std::exchange(clicks, 0) << " clicks, " << std::exchange(keys, 0) << " keys\n"; };
    QMainWindow window;
    try {
        NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
        const auto open = [&] {
            auto* panel = new WalletAccountPanel(core.request(), [] { return true; }, &hub, true, false, nullptr);
            window.setCentralWidget(panel);
            panel->refreshWallet();
            settle();
            return panel;
        };
        window.resize(1440, 740);
        window.show();
        window.activateWindow();
        auto* panel = open();
        auto& book = AddressBook::shared(true);
        const auto dialog = [] { return QApplication::activeModalWidget(); };
        const auto text = [](QWidget& root, const char* name) { return see<QLabel>(root, name)->text(); };
        const auto plain = [&](QWidget& root, const char* name) { return QString(text(root, name)).remove(QRegularExpression("<[^>]*>")).replace("&nbsp;", " "); };
        const auto field = [&](const char* name) { return see<QLineEdit>(window, name); };
        const auto value = [&](const char* name) { return field(name)->text(); };
        const auto focused = [](const char* name) { return QApplication::focusWidget() && QApplication::focusWidget()->objectName() == name; };
        const auto enabled = [&](const char* name) { return see<QPushButton>(window, name)->isEnabled(); };
        const auto message = [&] { return visible(window, "pgn-wallet-send-message") ? text(window, "pgn-wallet-send-message") : QString(); };
        const auto notice = [&] { return visible(window, "pgn-wallet-lost-notice") ? static_cast<WalletNotice*>(see(window, "pgn-wallet-lost-notice"))->text() : QString(); };
        const auto review = [&] { until([&] { return dialog() != nullptr; }, 1500, "the review opens"); };
        const auto agree = [&] {
            until([&] { return dialog() && see<QPushButton>(*dialog(), "pgn-wallet-review-send")->isEnabled(); }, 5000, "Send opens after its delay");
            click(*dialog(), "pgn-wallet-review-send");
            until([&] { return !dialog(); }, 1000, "the review closes");
            settle(60);
        };
        const auto fill = [&](const char* name, const QString& words) { click(window, name); press(Qt::Key_A, Qt::ControlModifier); type(words); };
        const auto wipe = [&](const char* name) { click(window, name); press(Qt::Key_A, Qt::ControlModifier); press(Qt::Key_Delete); };
        const auto ready = [&] { until([&] { return plain(window, "pgn-wallet-send-fee").contains("tPGN"); }, 1500, "the fee is known before the review"); };
        const auto draft = [&](int number) { return core.drafts["draft" + QString::number(0xd0000 + number, 16)]; };

        // 1. The first time: an address in a message, no contact, no help.
        tab(window, "Send");
        picture(window, "first-time");
        clicks = keys = 0;
        QApplication::clipboard()->setText(" " + stranger + "\n");
        click(window, "pgn-wallet-recipient");
        field("pgn-wallet-recipient")->paste();
        ++keys;
        settle();
        need(text(window, "pgn-wallet-recipient-state").contains("Valid testnet address") && text(window, "pgn-wallet-recipient-state").contains("never paid"), "a pasted address is checked at once, spaces and all");
        need(!enabled("pgn-wallet-review-payment") && core.sent.isEmpty(), "nothing to review without an amount");
        press(Qt::Key_Return);
        need(focused("pgn-wallet-amount"), "Enter goes to the amount");
        type("12.5");
        ready();
        need(plain(window, "pgn-wallet-send-fee") == "0.0000015300 tPGN" && plain(window, "pgn-wallet-send-total") == "12.5000015300 tPGN", "the exact fee and total, before the review");
        click(window, "pgn-wallet-send-note");
        type("Christmas");
        need(!text(window, "pgn-wallet-send-to").contains(QChar(0x2026)) && plain(window, "pgn-wallet-send-to").remove(QChar(0x200b)).contains(stranger), "the address is shown whole, in one piece");
        picture(window, "first-time-ready");
        press(Qt::Key_Return);
        review();
        need(see<QPushButton>(*dialog(), "pgn-wallet-review-cancel")->isDefault() && !see<QPushButton>(*dialog(), "pgn-wallet-review-send")->isEnabled(), "Cancel is the default, Send waits");
        need(plain(*dialog(), "pgn-wallet-review-recipient").remove(QChar(0x200b)) == stranger && text(*dialog(), "pgn-wallet-review-fee") == "0.0000015300 tPGN", "the whole address and the exact fee");
        picture(window, "first-time-review");
        need(core.sent.isEmpty(), "nothing has left before the review is confirmed");
        agree();
        need(core.sent.size() == 1 && draft(int(core.drafts.size()) - 1).outputs.first() == std::pair(stranger, 125000000000LL), "exactly what was reviewed left");
        need(message().startsWith("Payment sent: 12.5 tPGN"), "said: " + message().toStdString());
        picture(window, "first-time-sent");
        report("first payment, pasted address, with a note");
        click(window, "pgn-wallet-proof-sent");
        const auto proof = QApplication::clipboard()->text();
        need(proof.contains(stranger) && proof.contains("12.5 tPGN") && proof.contains("Transaction 7777") && !proof.contains("Christmas"), "a proof to share, without the private note");
        click(window, "pgn-wallet-name-sent");
        need(dialog() && focused("pgn-contact-name"), "the person paid can be named after the payment");
        type("Exchange");
        press(Qt::Key_Return);
        until([&] { return !dialog(); }, 500, "named");
        need(book.nameOf(stranger) == "Exchange", "in the contacts");
        for (const auto& [name, to] : {std::pair("Robert", robert), std::pair("Dejan", dejan)}) {
            pgn::wallet::Contact contact;
            contact.name = name;
            contact.address = to;
            need(book.add({contact}).isEmpty(), "a contact more");
        }

        // 2. Every day.
        clicks = keys = 0;
        click(window, "pgn-wallet-recipient");
        type("rob");
        press(Qt::Key_Return);
        need(value("pgn-wallet-recipient") == robert && focused("pgn-wallet-amount"), "rob, Enter: Robert, and the amount is next");
        type("2.5");
        press(Qt::Key_Return);
        review();
        need(text(*dialog(), "pgn-wallet-review-name") == "Robert", "Enter opens the review even before the fee is known");
        until([&] { return see<QPushButton>(*dialog(), "pgn-wallet-review-send")->isEnabled(); }, 5000, "Send opens");
        for (int i = 0; i < 5 && !focused("pgn-wallet-review-send"); ++i) press(Qt::Key_Tab);
        press(Qt::Key_Space);
        until([&] { return core.sent.size() == 2; }, 1000, "paid by keyboard");
        settle(60);
        report("pay Robert by keyboard");
        need(message().startsWith("Payment sent to Robert: 2.5 tPGN"), "said, with the name");
        click(window, "pgn-pay-again-1");
        need(value("pgn-wallet-recipient") == stranger && value("pgn-wallet-amount") == "12.5" && value("pgn-wallet-send-note") == "Christmas", "Pay again brings back whom, how much and why");
        ready();
        click(window, "pgn-wallet-review-payment");
        review();
        agree();
        need(core.sent.size() == 3, "paid again");
        report("pay again by mouse");
        // Several people in one payment, with one fee.
        fill("pgn-wallet-recipient", "rob");
        press(Qt::Key_Return);
        need(!visible(window, "pgn-wallet-send-message") && !visible(window, "pgn-wallet-proof-sent"), "the next payment is begun: what was said of the last one is put away");
        type("1");
        click(window, "pgn-wallet-add-recipient");
        need(focused("pgn-wallet-recipient-2"), "the new line is ready");
        type("dej");
        press(Qt::Key_Return);
        type("3");
        ready();
        picture(window, "two-people");
        click(window, "pgn-wallet-review-payment");
        review();
        picture(window, "two-people-review");
        agree();
        need(core.sent.size() == 4 && draft(int(core.drafts.size()) - 1).outputs.size() == 2 && message().startsWith("Payment sent to 2 recipients: 4 tPGN"), "two people, one payment");
        report("two people at once");
        // Everything.
        const auto whole = core.trusted;
        fill("pgn-wallet-recipient", "rob");
        press(Qt::Key_Return);
        click(window, "pgn-wallet-max");
        ready();
        need(value("pgn-wallet-amount") == pgn::wallet::formatAtomicPgn(whole - core.fee, true) && plain(window, "pgn-wallet-send-left") == "0.0000000000 tPGN", "Max: everything, less the fee, to the last atom");
        picture(window, "max");
        click(window, "pgn-wallet-fee-1");
        until([&] { return core.options.value("fee_rate") == "10.000"; }, 1500, "the lowest fee is the one nodes accept");
        ready();
        need(value("pgn-wallet-amount") == pgn::wallet::formatAtomicPgn(whole - 1410, true), "and Max follows the fee");
        click(window, "pgn-wallet-fee-2");
        type("0.0000005");
        until([&] { return text(window, "pgn-wallet-fee-state").startsWith("Below the least"); }, 500, "a fee nodes would refuse is said while typing");
        settle(500);
        need(!enabled("pgn-wallet-review-payment"), "and such a payment is not proposed for review");
        picture(window, "fee-too-low");
        fill("pgn-wallet-fee-rate", "0.00005");
        until([&] { return core.options.value("fee_rate") == "500.000"; }, 1500, "one's own fee");
        click(window, "pgn-wallet-fee-0");
        fill("pgn-wallet-amount", "1");
        need(!see<QPushButton>(window, "pgn-wallet-max")->isChecked(), "typing an amount leaves Max");
        report("everything, and three fees");

        // The coins chosen by hand.
        wipe("pgn-wallet-recipient");
        wipe("pgn-wallet-amount");
        QByteArrayList raw; // the words of PGN Core itself: `amount` in coins, and no sum in atoms
        for (int i = 0; i < 3; ++i)
            raw.append(QString(R"({"txid":"%1","vout":%2,"address":"%3","scriptPubKey":"0014","amount":%4.0000000000,"confirmations":%5,"spendable":true,"solvable":true,"parent_descs":[],"safe":%6})")
                .arg(QString(64, QChar('a' + i))).arg(i).arg(address(60 + i)).arg((i + 1) * 5).arg(200 + i).arg(i != 2 ? "true" : "false").toUtf8());
        core.coins = FakeCore::told("listunspent", '[' + raw.join(',') + ']').toArray();
        click(window, "pgn-wallet-choose-coins");
        settle();
        need(dialog() && see<QTableWidget>(*dialog(), "pgn-wallet-coins-table")->rowCount() == 2, "the coins that can be spent, and only those");
        auto* pieces = see<QTableWidget>(*dialog(), "pgn-wallet-coins-table");
        press(Qt::Key_Space);
        need(see<QLabel>(*dialog(), "pgn-wallet-coins-sum")->text().contains("1 of 2 coins: 10 "), "the space bar ticks a coin, the largest first");
        clickAt(pieces->viewport(), QPoint(pieces->columnViewportPosition(1) + 40, pieces->rowViewportPosition(1) + 8));
        need(see<QLabel>(*dialog(), "pgn-wallet-coins-sum")->text().contains("2 of 2 coins: 15 "), "a click anywhere on the line too");
        clickAt(pieces->viewport(), QPoint(pieces->columnViewportPosition(1) + 40, pieces->rowViewportPosition(0) + 8));
        picture(*dialog(), "coins");
        click(*dialog(), "pgn-wallet-coins-use");
        settle();
        need(text(window, "pgn-wallet-send-available").contains("the coin you chose: 5 "), "the form counts with that coin");
        fill("pgn-wallet-recipient", robert);
        fill("pgn-wallet-amount", "7");
        need(text(window, "pgn-wallet-amount-state").contains("More than the coins you chose"), "and says when it is too small");
        click(window, "pgn-wallet-max");
        ready();
        need(core.inputs.size() == 1 && core.inputs[0].toObject().value("txid") == QString(64, 'a'), "PGN Core is asked to take that one, and no other");
        picture(window, "coin-chosen");
        click(window, "pgn-wallet-choose-coins");
        settle();
        click(*dialog(), "pgn-wallet-coins-none");
        click(*dialog(), "pgn-wallet-coins-use");
        ready();
        need(core.inputs.isEmpty() && text(window, "pgn-wallet-send-available").startsWith("Available"), "none ticked: PGN Core chooses again");
        wipe("pgn-wallet-recipient");
        wipe("pgn-wallet-amount");
        report("choosing the coins");

        // 3. Clumsy hands.
        fill("pgn-wallet-amount", "2,5");
        need(value("pgn-wallet-amount") == "2.5", "a comma typed becomes the point it stands for");
        QApplication::clipboard()->setText("1,000");
        field("pgn-wallet-amount")->selectAll();
        field("pgn-wallet-amount")->paste();
        settle();
        need(!enabled("pgn-wallet-review-payment") && text(window, "pgn-wallet-amount-state").contains("point"), "a pasted 1,000 is refused: a thousand, or one?");
        for (const char* bad : {"0", "-1", "1e3", "99999.5", "1.00000000001", "abc"}) {
            fill("pgn-wallet-amount", bad);
            need(!enabled("pgn-wallet-review-payment") && !text(window, "pgn-wallet-amount-state").isEmpty(), std::string("refused, and said: ") + bad);
        }
        fill("pgn-wallet-amount", "99999");
        picture(window, "too-much");
        fill("pgn-wallet-amount", "1");
        fill("pgn-wallet-recipient", "tpgn1qwrong");
        need(!enabled("pgn-wallet-review-payment"), "a wrong address cannot be paid");
        press(Qt::Key_Return, Qt::ControlModifier);
        need(!dialog() && focused("pgn-wallet-recipient"), "Ctrl+Enter goes to what is wrong");
        fill("pgn-wallet-recipient", robert);
        click(window, "pgn-wallet-add-recipient");
        type(otherSpelling(robert)); // the same person, as Core writes the address
        need(text(window, "pgn-wallet-recipient-state-2").contains("already above"), "the same person twice is said");
        picture(window, "same-twice");
        click(window, "pgn-wallet-remove-2");
        need(!visible(window, "pgn-wallet-recipient-2"), "one line again");
        ready();
        const auto before = core.sent.size();
        auto* pay = see(window, "pgn-wallet-review-payment");
        clickAt(pay, pay->rect().center(), Qt::LeftButton, true);
        review();
        int reviews = 0;
        for (auto* one : QApplication::topLevelWidgets()) reviews += one->isVisible() && one->objectName() == "pgn-wallet-review";
        need(reviews == 1, "a double click opens one review");
        press(Qt::Key_Escape);
        until([&] { return !dialog(); }, 500, "Esc leaves");
        need(core.sent.size() == before && value("pgn-wallet-recipient") == robert && value("pgn-wallet-amount") == "1", "nothing left, the form is kept");
        report("clumsy hands");

        // 4. The unexpected.
        core.locked = true;
        panel->refreshWallet();
        settle();
        auto* sending = static_cast<WalletSendPage*>(see<QWidget>(window, "pgn-wallet-send-page"));
        QStringList told, given{"wrong one", core.passphrase};
        sending->askPassphrase = [&](const QString& problem) { told.append(problem); return given.isEmpty() ? QString{} : given.takeFirst(); };
        ready();
        click(window, "pgn-wallet-review-payment");
        review();
        agree();
        until([&] { return core.sent.size() == before + 1; }, 1000, "paid by an encrypted wallet");
        need(told.size() == 2 && told[0].isEmpty() && told[1].contains("not right"), "the passphrase comes last, and is asked again when it is wrong");
        need(!core.open && core.asked.lastIndexOf("walletlock") < core.asked.lastIndexOf("sendrawtransaction"), "the wallet locks again as soon as the payment is signed, before it leaves");
        fill("pgn-wallet-recipient", "rob");
        press(Qt::Key_Return);
        type("1");
        ready();
        click(window, "pgn-wallet-review-payment");
        review();
        agree();
        need(core.sent.size() == before + 1 && message().contains("Nothing was sent") && value("pgn-wallet-recipient") == robert, "giving up sends nothing and keeps the form");
        core.locked = false;
        panel->refreshWallet();
        settle();
        core.sendError = "Core RPC error (-26): min relay fee not met";
        ready();
        click(window, "pgn-wallet-review-payment");
        review();
        agree();
        need(message().contains("Nothing was sent") && message().contains("Automatic or Lowest"), "a refusal says where the coins are and what to do");
        picture(window, "refused");
        core.sendError.clear();
        // The answer is lost, and the payment had left.
        core.loss = FakeCore::Loss::Leaves;
        core.silence = "gettransaction"; // the node is slow to say more
        ready();
        click(window, "pgn-wallet-review-payment");
        review();
        agree();
        const auto sent = core.sent.size();
        need(sent == before + 3, "sent once");
        need(notice().isEmpty() && message().contains("looking for it"), "the lost answer is said as it is");
        core.silence.clear();
        need(value("pgn-wallet-recipient").isEmpty(), "the form is empty: a second click cannot pay twice");
        panel->refreshWallet();
        until([&] { return notice().contains("did leave"); }, 1000, "Horizon finds it by its number");
        picture(window, "lost-but-left");
        // The answer is lost, and the payment had not left; Horizon is closed and opened again in between.
        core.loss = FakeCore::Loss::Vanishes;
        fill("pgn-wallet-recipient", "rob");
        press(Qt::Key_Return);
        type("1");
        ready();
        click(window, "pgn-wallet-review-payment");
        review();
        agree();
        need(message().contains("may have left") && message().contains("No need to send it again"), "not called a failure");
        picture(window, "lost-and-unknown");
        core.loss = FakeCore::Loss::None;
        panel = open();
        tab(window, "Send");
        sending = static_cast<WalletSendPage*>(see<QWidget>(window, "pgn-wallet-send-page"));
        need(notice().isEmpty(), "too early to say");
        sending->lostAfterSeconds = 0;
        for (int i = 0; i < 3 && notice().isEmpty(); ++i) { panel->refreshWallet(); settle(60); }
        need(notice().contains("did not leave") && notice().contains("No coin was taken"), "found even after a restart: it never left");
        picture(window, "lost-and-not-left");
        click(*see(window, "pgn-wallet-lost-notice"), "pgn-wallet-notice-act");
        need(value("pgn-wallet-recipient") == robert && value("pgn-wallet-amount") == "1", "one click fills the form again");
        need(core.sent.size() == sent + 1, "nothing was sent behind the user's back");
        // Enter, then another choice before the wallet has answered: the review of the first must not open by itself.
        core.silence = "walletcreatefundedpsbt";
        fill("pgn-wallet-amount", "3");
        press(Qt::Key_Return);
        core.silence.clear();
        fill("pgn-wallet-amount", "2");
        ready();
        settle(500);
        need(!dialog(), "no review opens for a payment that was changed since");
        // The node goes away.
        sending->askAgainMs = 300;
        core.reachable = false;
        fill("pgn-wallet-amount", "4");
        until([&] { return !enabled("pgn-wallet-review-payment"); }, 1500, "no review without a node");
        until([&] { return text(window, "pgn-wallet-send-fee").contains("doesn't answer"); }, 1500, "the absent node is said in plain words");
        picture(window, "node-away");
        core.reachable = true;
        until([&] { return enabled("pgn-wallet-review-payment") && text(window, "pgn-wallet-send-fee").contains("tPGN"); }, 3000, "the node is back: the fee is asked again by itself");
        need(!dialog(), "and no review opens by itself");
        // The node announces a fee, and its payment costs more: no review opens.
        core.hiddenFee = 5000;
        fill("pgn-wallet-amount", "6");
        until([&] { return text(window, "pgn-wallet-send-fee").contains("could not be verified"); }, 1500, "a fee that is not the one of the payment is refused in plain words");
        need(!enabled("pgn-wallet-review-payment"), "and the payment cannot be reviewed");
        core.hiddenFee = 0;
        fill("pgn-wallet-amount", "5");
        ready();
        report("the unexpected");

        // 5. A great many.
        for (int i = 2; i <= 20; ++i) {
            click(window, "pgn-wallet-add-recipient");
            QApplication::clipboard()->setText(address(100 + i));
            see<QLineEdit>(window, ("pgn-wallet-recipient-" + std::to_string(i)).c_str())->paste();
            press(Qt::Key_Return);
            type("0.1");
        }
        need(!enabled("pgn-wallet-add-recipient"), "twenty people at most");
        ready();
        picture(window, "twenty-people");
        click(window, "pgn-wallet-review-payment");
        review();
        std::cout << "REVIEW of twenty is " << dialog()->height() << " pixels high\n";
        picture(window, "twenty-people-review");
        press(Qt::Key_Escape);
        settle();
        for (const auto size : {QSize(960, 555), QSize(1280, 640), QSize(1920, 920)}) {
            window.resize(size);
            settle(80);
            if (window.width() > size.width() || window.height() > size.height()) std::cout << "CUT needs " << window.width() << "x" << window.height() << " in " << size.width() << "x" << size.height() << "\n";
            picture(window, QString("twenty-%1").arg(size.width()));
        }
        // One after the other, whichever the list shows.
        for (int left = 20; left > 1; --left) {
            QWidget* shown = nullptr;
            for (int i = 20; i >= 2 && !shown; --i)
                for (auto* one : window.findChildren<QPushButton*>(QString("pgn-wallet-remove-%1").arg(i))) if (one->isVisible() && one->visibleRegion().boundingRect() == one->rect()) shown = one;
            need(shown, "a recipient can be removed");
            click(shown);
        }
        need(!visible(window, "pgn-wallet-remove-2"), "one recipient left");
        for (const auto size : {QSize(960, 555), QSize(1280, 640), QSize(1920, 920)}) {
            window.resize(size);
            settle(80);
            picture(window, QString("one-%1").arg(size.width()));
        }
        window.resize(1440, 740);
        settle(80);
        report("a great many");

        // 6. With the older functions: another wallet during the review, then the Mining wallet and its own limits.
        ready();
        click(window, "pgn-wallet-review-payment");
        review();
        const auto last = core.sent.size();
        FakeMining mining;
        panel->selectProvider(mining.request(), [] { return true; }, true);
        settle(120);
        need(!dialog() && core.sent.size() == last && value("pgn-wallet-recipient").isEmpty(), "another wallet closes the review: nothing leaves");
        need(!visible(window, "pgn-wallet-add-recipient") && !visible(window, "pgn-wallet-fee-0"), "the Mining wallet shows only what it can do");
        panel->refreshWallet();
        settle();
        fill("pgn-wallet-recipient", "rob");
        press(Qt::Key_Return);
        type("3");
        ready();
        need(plain(window, "pgn-wallet-send-fee") == "0.0000004000 tPGN", "its fee too is exact");
        picture(window, "mining-ready");
        mining.busy = 2; // it reads the chain for a moment
        fill("pgn-wallet-amount", "4");
        until([&] { return text(window, "pgn-wallet-send-fee").contains("Asking"); }, 1500, "the page says that it is asking");
        settle(500);
        need(text(window, "pgn-wallet-send-fee").contains("Asking") && enabled("pgn-wallet-review-payment"), "a busy wallet is not an error");
        until([&] { return mining.busy == 0 && text(window, "pgn-wallet-send-fee").contains("tPGN"); }, 4000, "asked again by itself, the fee comes");
        fill("pgn-wallet-amount", "3");
        ready();
        mining.changes = 1;
        click(window, "pgn-wallet-review-payment");
        review();
        agree();
        need(mining.paid.size() == 1 && message().startsWith("Payment sent"), "a block between the review and the payment asks nothing more");
        fill("pgn-wallet-recipient", "rob");
        press(Qt::Key_Return);
        click(window, "pgn-wallet-max");
        ready();
        need(value("pgn-wallet-amount") == pgn::wallet::formatAtomicPgn(mining.balance() - FakeMining::feeOf(5), true), "Max of five coins");
        mining.coins = 30;
        panel->refreshWallet();
        settle();
        if (!see<QPushButton>(window, "pgn-wallet-max")->isChecked()) click(window, "pgn-wallet-max");
        until([&] { return message().contains("eight coins at most"); }, 2000, "Max of thirty coins says why it is not everything");
        const auto most = pgn::wallet::parsePgnTransfer(value("pgn-wallet-amount")).value_or(0);
        need(most > 8 * mining.coin / 100 * 99 && most < 8 * mining.coin, "and proposes what eight coins can pay");
        picture(window, "mining-max-eight");
        fill("pgn-wallet-amount", "2");
        ready();
        mining.silent = true;
        click(window, "pgn-wallet-review-payment");
        review();
        agree();
        need(visible(window, "pgn-wallet-retry") && message().contains("can't leave twice"), "a saved payment waits, and says so");
        picture(window, "mining-saved");
        click(window, "pgn-wallet-retry");
        need(message().contains("stays saved"), "still no network");
        mining.silent = false;
        click(window, "pgn-wallet-retry");
        need(message().startsWith("Payment sent") && !visible(window, "pgn-wallet-retry") && mining.paid.size() == 2, "the same payment, once");
        report("with the older functions");
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (after " << checks << " checks)\n";
        try { picture(window, "FAILED"); } catch (...) {}
        std::cerr.flush();
        std::_Exit(1);
    }
    std::cout << "PASS " << checks << " checks: payments walked by hand\n";
}
