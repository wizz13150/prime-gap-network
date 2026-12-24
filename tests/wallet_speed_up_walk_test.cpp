// "Speed up" by hand: a payment that waits for its block takes a higher fee. Real clicks and keys on an offscreen window.
// Usage: pgn-wallet-speed-up-walk [folder for the pictures]
//        pgn-wallet-speed-up-walk --core <port> <user:password> [folder]   the same gesture with a real disposable Core
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <QMainWindow>
#include <QSettings>
#include <QTcpSocket>
#include <QTemporaryDir>
using namespace human;
using namespace pgn::ui;

// A real node, asked as Horizon asks it.
struct RealCore {
    quint16 port{};
    QByteArray login;
    bool cut{}; // the answer to the next payment is lost on its way back
    void answer(const QString& method, const QJsonArray& params, const FakeCore::Done& done) const
    {
        const auto body = QJsonDocument(QJsonObject{{"jsonrpc", "1.0"}, {"id", "faster"}, {"method", method}, {"params", params}}).toJson(QJsonDocument::Compact);
        QTcpSocket socket;
        socket.connectToHost("127.0.0.1", port);
        if (!socket.waitForConnected(3000)) return done({}, "Core RPC read failed (1): " + socket.errorString());
        socket.write("POST /wallet/PGN HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\nAuthorization: Basic " + login.toBase64() + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        QByteArray all;
        while (socket.waitForReadyRead(20000)) all += socket.readAll();
        if (cut && method == "sendrawtransaction") return done({}, "Core RPC read failed (4): Socket operation timed out");
        const auto raw = all.mid(all.indexOf("\r\n\r\n") + 4);
        const auto reply = QJsonDocument::fromJson(raw).object();
        if (const auto fault = reply.value("error").toObject(); !fault.isEmpty()) return done({}, QString("Core RPC error (%1): %2").arg(fault.value("code").toInt()).arg(fault.value("message").toString()));
        const auto exact = pgn::wallet::annotateExactRpcMoney(raw, "faster", method, reply.value("result"));
        done(exact.value, exact.error);
    }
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
    QApplication::setApplicationName("speed up walk");
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    const bool real = argc > 3 && QByteArray(argv[1]) == "--core";
    if (const int at = real ? 4 : 1; argc > at) { folder = QString::fromLocal8Bit(argv[at]); QDir().mkpath(folder); }
    FakeCore core;
    core.spell = [](const QString& address) { return otherSpelling(address); };
    core.changeTo = address(70);
    RealCore node;
    if (real) node = {quint16(QByteArray(argv[2]).toUInt()), QByteArray(argv[3])};
    const auto robert = address(1), stranger = address(4);
    auto& journal = pgn::wallet::PaymentJournal::shared(true);
    QMainWindow window;
    const auto dialog = [] { return QApplication::activeModalWidget(); };
    const auto said = [&](const char* name) { return dialog() && visible(*dialog(), name) ? see<QLabel>(*dialog(), name)->text() : QString(); };
    const auto atoms = [](const QString& text) { return pgn::wallet::parsePgnTransfer(text.section(' ', 0, 0)).value_or(-1); };
    try {
        need(pgn::wallet::AddressBook::shared(true).save({"Robert", robert, {}, 0, {}}).isEmpty(), "Robert is a contact");
        NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
        const pgn::wallet::WalletRequest request = real ? pgn::wallet::WalletRequest([&node](const QString& method, const QJsonArray& args, auto done) { node.answer(method, args, done); }) : pgn::wallet::WalletRequest(core.request());
        auto* panel = new WalletAccountPanel(request, [] { return true; }, &hub, true, false, nullptr);
        window.setCentralWidget(panel);
        window.resize(1440, 740);
        window.show();
        window.activateWindow();
        for (auto* button : panel->findChildren<QPushButton*>()) if (button->text() == "Refresh wallet") button->setObjectName("pgn-wallet-refresh");
        settle(400);
        auto* table = panel->findChild<QTableWidget*>("pgn-wallet-transactions");
        const auto read = [&] { core.tip += "+"; click(window, "pgn-wallet-refresh"); settle(150); };
        const auto pay = [&](const QString& to, const QString& amount) {
            tab(window, "Send");
            click(window, "pgn-wallet-recipient"); press(Qt::Key_A, Qt::ControlModifier); type(to);
            click(window, "pgn-wallet-amount"); press(Qt::Key_A, Qt::ControlModifier); type(amount);
            until([&] { return see<QLabel>(window, "pgn-wallet-send-fee")->text().contains("tPGN"); }, 4000, "the fee is known");
            click(window, "pgn-wallet-review-payment");
            until([&] { return dialog() && see<QPushButton>(*dialog(), "pgn-wallet-review-send")->isEnabled(); }, 6000, "the review");
            click(*dialog(), "pgn-wallet-review-send");
            settle(200);
            const auto message = see<QLabel>(window, "pgn-wallet-send-message")->text();
            need(message.startsWith("Payment sent"), "sent: " + message.toStdString());
            const auto txid = message.section(' ', -1);
            tab(window, "History");
            settle(150);
            for (int i = 0; i < table->rowCount(); ++i) if (table->item(i, 0)->data(HistoryEntry).toJsonObject().value("txid") == txid) table->selectRow(i);
            settle();
            return txid;
        };
        const auto stateOf = [&](const QString& txid) { for (int i = 0; i < table->rowCount(); ++i) if (table->item(i, 0)->data(HistoryEntry).toJsonObject().value("txid") == txid) return table->item(i, 4)->text(); return QString("absent"); };
        const auto chosen = [&] { const auto* item = table->item(table->currentRow(), 0); return item ? item->data(HistoryEntry).toJsonObject().value("txid").toString() : QString(); };
        const auto open = [&] { click(window, "pgn-wallet-entry-speed-up"); until([&] { return dialog() && dialog()->objectName() == "pgn-wallet-speed-up"; }, 2000, "the window of the fee"); };
        const auto ready = [&] { until([&] { return dialog() && see<QPushButton>(*dialog(), "pgn-wallet-speed-up-send")->isEnabled(); }, 8000, "the price is known and the delay is over; says " + said("pgn-wallet-speed-up-message").toStdString()); };
        const auto close = [&] { click(*dialog(), "pgn-wallet-speed-up-cancel"); settle(150); };
        const auto gifts = [&] { return real ? -1 : int(core.sent.size()); };

        // 1. Every day.
        const auto first = pay(robert, "2");
        need(visible(window, "pgn-wallet-entry-speed-up"), "a payment that waits can be hurried");
        click(window, "pgn-wallet-entry-note"); type("Bread"); press(Qt::Key_Return); settle();
        for (int i = 0; i < table->rowCount(); ++i) if (table->item(i, 0)->data(HistoryEntry).toJsonObject().value("txid") == first) table->selectRow(i);
        picture(window, "waits");
        open();
        need(!see<QPushButton>(*dialog(), "pgn-wallet-speed-up-send")->isEnabled(), "nothing can leave at the first glance");
        ready();
        const auto before = atoms(said("pgn-wallet-speed-up-before")), after = atoms(said("pgn-wallet-speed-up-after")), more = atoms(said("pgn-wallet-speed-up-more")), total = atoms(said("pgn-wallet-speed-up-total"));
        std::cout << "FEE " << before << " -> " << after << " atoms, total " << total << "\n";
        need(before > 0 && after >= 2 * before && more == after - before && total == 20000000000LL + after, "the fee before, the fee after, what is added and the exact total");
        need(see<QLabel>(*dialog(), "pgn-wallet-speed-up-recipient")->text().remove(QChar(0x200b)) == robert, "the whole address, as it was given");
        picture(window, "automatic");
        click(*dialog(), "pgn-wallet-speed-up-fee-1");
        ready();
        const auto lowest = atoms(said("pgn-wallet-speed-up-after"));
        need(lowest > before && lowest < after, "the least that nodes accept costs less");
        click(*dialog(), "pgn-wallet-speed-up-fee-2");
        type("0.0000000001");
        settle(500);
        need(said("pgn-wallet-speed-up-rate-state").contains("Below the least") && !see<QPushButton>(*dialog(), "pgn-wallet-speed-up-send")->isEnabled(), "a fee too low is refused at once");
        picture(window, "too-low");
        press(Qt::Key_A, Qt::ControlModifier);
        type("0.0001");
        settle(500);
        ready();
        const auto own = atoms(said("pgn-wallet-speed-up-after"));
        need(own > after, "one's own fee");
        const int count = gifts();
        click(*dialog(), "pgn-wallet-speed-up-send");
        until([&] { return said("pgn-wallet-speed-up-message").startsWith("Done"); }, 5000, "it left; says " + said("pgn-wallet-speed-up-message").toStdString());
        picture(window, "done");
        close();
        const auto faster = chosen();
        need(faster != first && faster.size() == 64, "the new version is the one shown");
        need(stateOf(first) == "Replaced" && stateOf(faster) == "Unconfirmed", "one replaced, one that waits: " + stateOf(first).toStdString() + " / " + stateOf(faster).toStdString());
        need(real || gifts() == count + 1, "one sending");
        const auto kept = journal.payments("core:PGN", 50);
        need(kept.size() == 1 && kept.first().txid == faster && kept.first().fee == own && kept.first().note == "Bread" && !journal.payment(first), "one payment in the list of Horizon, with its new fee and its note");
        need(journal.paid(pgn::wallet::checkAddress(robert, true).script).times == 1, "Robert was paid once");
        picture(window, "replaced");
        for (int i = 0; i < table->rowCount(); ++i) if (table->item(i, 0)->data(HistoryEntry).toJsonObject().value("txid") == first) table->selectRow(i);
        settle();
        need(!visible(window, "pgn-wallet-entry-speed-up"), "the first version is not hurried again");
        tab(window, "Balances");
        settle(100);
        need(!visible(window, "pgn-wallet-news"), "and nobody is told that the payment will not arrive");
        picture(window, "balances");
        std::cout << "WALK every day: " << std::exchange(clicks, 0) << " clicks, " << std::exchange(keys, 0) << " keys\n";

        // 2. Once more, and its answer lost on the way back: the history finds it.
        tab(window, "History");
        for (int i = 0; i < table->rowCount(); ++i) if (table->item(i, 0)->data(HistoryEntry).toJsonObject().value("txid") == faster) table->selectRow(i);
        settle();
        open();
        ready();
        need(atoms(said("pgn-wallet-speed-up-before")) == own, "its fee now is the new one");
        core.loss = FakeCore::Loss::Leaves;
        node.cut = true;
        click(*dialog(), "pgn-wallet-speed-up-send");
        until([&] { return said("pgn-wallet-speed-up-message").contains("nobody is paid twice"); }, 5000, "a lost answer claims nothing");
        core.loss = FakeCore::Loss::None;
        node.cut = false;
        picture(window, "no-answer");
        close();
        read();
        need(stateOf(faster) == "Replaced" && journal.payments("core:PGN", 50).size() == 1 && journal.payments("core:PGN", 50).first().txid != faster, "the history finds the version that left, and the list follows it");
        need(journal.paid(pgn::wallet::checkAddress(robert, true).script).times == 1, "Robert was still paid once");

        // 3. Several people, and everything that was left.
        if (!real) {
            const auto latest = journal.payments("core:PGN", 50).first().txid;
            const auto sent = core.sent.size();
            // A block comes while the user reads.
            for (int i = 0; i < table->rowCount(); ++i) if (table->item(i, 0)->data(HistoryEntry).toJsonObject().value("txid") == latest) table->selectRow(i);
            settle();
            open();
            ready();
            for (qsizetype i = 0; i < core.entries.size(); ++i) { auto one = core.entries[i].toObject(); if (one.value("txid") == latest) one.insert("confirmations", 1); else one.insert("confirmations", -1); core.entries[i] = one; }
            click(*dialog(), "pgn-wallet-speed-up-send");
            until([&] { return said("pgn-wallet-speed-up-message").contains("already in a block"); }, 3000, "a payment in a block is refused");
            need(core.sent.size() == sent, "and nothing leaves");
            picture(window, "in-a-block");
            close();
            read();
            need(!visible(window, "pgn-wallet-entry-speed-up") && stateOf(faster) == "Replaced", "no such button on a payment in a block, and its first versions stay \"Replaced\"");
            // The first version arrives after all: the line goes back to it.
            const auto one = pay(stranger, "3");
            open(); ready(); click(*dialog(), "pgn-wallet-speed-up-send"); settle(200); close();
            const auto two = chosen();
            for (qsizetype i = 0; i < core.entries.size(); ++i) {
                auto line = core.entries[i].toObject();
                if (line.value("txid") == one) { line.insert("confirmations", 1); line.remove("mempoolconflicts"); }
                if (line.value("txid") == two) { line.insert("confirmations", -1); line.insert("walletconflicts", QJsonArray{one}); }
                core.entries[i] = line;
            }
            read();
            need(journal.payment(one) && !journal.payment(two) && stateOf(two) == "Replaced", "the version in a block is the payment");
            // What can't be replaced says why.
            const auto refusal = [&](const char* what, const char* words) {
                open();
                until([&] { return said("pgn-wallet-speed-up-message").contains(words); }, 8000, std::string(what) + "; says " + said("pgn-wallet-speed-up-message").toStdString());
                need(!visible(*dialog(), "pgn-wallet-speed-up-send") || !see<QPushButton>(*dialog(), "pgn-wallet-speed-up-send")->isEnabled(), std::string(what) + ": nothing can leave");
                picture(window, QString("refused-%1").arg(QString(what).replace(' ', '-')));
                close();
            };
            const auto three = pay(robert, "4");
            const auto given = core.sent.size();
            core.followers = 1; refusal("its change is spent", "Speed up that one instead"); core.followers = 0;
            core.evicted.append(three); refusal("not held", "doesn't hold this payment"); core.evicted.removeAll(three);
            core.feeError = "Core RPC error (-4): Insufficient funds"; refusal("nothing left", "never takes it out of what you send"); core.feeError.clear();
            core.failure = "gettransaction"; refusal("no answer", "doesn't answer"); core.failure.clear();
            core.swaps = true;
            open(); ready(); click(*dialog(), "pgn-wallet-speed-up-send");
            until([&] { return said("pgn-wallet-speed-up-message").contains("both could be paid"); }, 3000, "a signed payment without the first coins never leaves");
            core.swaps = false;
            picture(window, "wrong-coins");
            ready();
            core.sendError = "Core RPC error (-26): insufficient fee, rejecting replacement";
            click(*dialog(), "pgn-wallet-speed-up-send");
            until([&] { return said("pgn-wallet-speed-up-message").contains("Choose Automatic, or a higher one"); }, 3000, "a refusal of the node is said in plain words");
            core.sendError.clear();
            close();
            need(core.sent.size() == given + 1 && stateOf(three) == "Unconfirmed" && journal.payment(three), "the payment still waits, and Horizon still knows it");
            // A locked wallet: its passphrase comes last, a wrong one first.
            core.locked = true;
            read();
            QStringList words{"wrong", "open sesame"};
            WalletSendPage* sending{};
            for (auto* one : panel->findChildren<QWidget*>()) if (auto* found = dynamic_cast<WalletSendPage*>(one)) sending = found;
            need(sending, "the Send page");
            sending->askPassphrase = [&](const QString&) { return words.isEmpty() ? QString() : words.takeFirst(); };
            for (int i = 0; i < table->rowCount(); ++i) if (table->item(i, 0)->data(HistoryEntry).toJsonObject().value("txid") == three) table->selectRow(i);
            settle();
            open(); ready();
            need(words.size() == 2, "the price is known without the passphrase");
            click(*dialog(), "pgn-wallet-speed-up-send");
            until([&] { return said("pgn-wallet-speed-up-message").startsWith("Done"); }, 3000, "a locked wallet pays once it is opened");
            need(words.isEmpty(), "asked twice");
            need(!core.open, "the wallet locks again as soon as the new version is signed");
            close();
            // Six people in one payment: every one of them can be read before signing.
            core.locked = false;
            read();
            tab(window, "Send");
            for (int i = 1; i <= 6; ++i) {
                if (i > 1) click(window, "pgn-wallet-add-recipient"); // the new line has the keys
                else { click(window, "pgn-wallet-recipient"); press(Qt::Key_A, Qt::ControlModifier); }
                type(address(100 + i)); press(Qt::Key_Return); type("0.1");
            }
            until([&] { return see<QLabel>(window, "pgn-wallet-send-fee")->text().contains("tPGN"); }, 4000, "the fee of six is known");
            click(window, "pgn-wallet-review-payment");
            until([&] { return dialog() && see<QPushButton>(*dialog(), "pgn-wallet-review-send")->isEnabled(); }, 6000, "the review of six");
            click(*dialog(), "pgn-wallet-review-send");
            settle(200);
            const auto six = see<QLabel>(window, "pgn-wallet-send-message")->text().section(' ', -1);
            tab(window, "History");
            settle(150);
            for (int i = 0; i < table->rowCount(); ++i) if (table->item(i, 0)->data(HistoryEntry).toJsonObject().value("txid") == six) table->selectRow(i);
            settle();
            open(); ready();
            picture(window, "six-people");
            const auto people = dialog()->findChildren<QLabel*>("pgn-wallet-speed-up-recipient");
            need(people.size() == 6 && visible(*dialog(), "pgn-wallet-speed-up-people"), "six people, six addresses to read");
            for (int i = 1; i <= 6; ++i) need(std::any_of(people.begin(), people.end(), [&](auto* one) { return one->text().remove(QChar(0x200b)) == address(100 + i); }), "the address of each");
            need(dialog()->height() < 700, "and the window keeps its size");
            close();
            // Another wallet is chosen while the window is open.
            pay(stranger, "5");
            open(); ready();
            const auto last = core.sent.size();
            panel->resetDisplayedWallet();
            settle(200);
            need(!dialog() && core.sent.size() == last, "the window closes with its wallet, and nothing leaves");
        }
        std::cout << "WALK the rest: " << std::exchange(clicks, 0) << " clicks, " << std::exchange(keys, 0) << " keys\n";
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (after " << checks << " checks)\n";
        try { picture(window, "FAILED"); if (dialog()) picture(window, "FAILED-dialog"); } catch (...) {}
        std::cerr.flush();
        std::_Exit(1);
    }
    std::cout << "PASS " << checks << " checks: a payment that waits takes a higher fee" << (real ? ", with a real disposable Core" : "") << std::endl;
    std::_Exit(0);
}
