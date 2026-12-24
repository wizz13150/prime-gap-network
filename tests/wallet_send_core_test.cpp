// The Send page with a real PGN Core: a disposable node, alone, with a wallet made for this test and worthless coins.
// Real clicks, real signatures, real refusals; the lost answers are made by cutting the reply on its way back.
// Usage: pgn-wallet-send-core-test <port> <user:password> [folder for the pictures]
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "ui/wallet_send_page.h"
#include "wallet/exact_rpc_money.h"
#include "wallet_human.h"
#include <QJsonDocument>
#include <QMainWindow>
#include <QTcpSocket>
#include <QTemporaryDir>
using namespace human;
using namespace pgn::ui;

struct RealCore {
    quint16 port{};
    QByteArray login;
    enum class Cut { None, AfterSending, BeforeSending } cut{};
    int sent{};
    QByteArray post(const QByteArray& body, QString& error) const
    {
        QTcpSocket socket;
        socket.connectToHost("127.0.0.1", port);
        if (!socket.waitForConnected(3000)) { error = "Core RPC read failed (1): " + socket.errorString(); return {}; }
        socket.write("POST /wallet/PGN HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\nAuthorization: Basic " + login.toBase64() + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        QByteArray all;
        while (socket.waitForReadyRead(20000)) all += socket.readAll();
        const auto at = all.indexOf("\r\n\r\n");
        if (at < 0) error = "Core RPC read failed (2): no answer";
        return at < 0 ? QByteArray{} : all.mid(at + 4);
    }
    void answer(const QString& method, const QJsonArray& params, const std::function<void(QJsonValue, QString)>& done)
    {
        const bool leaving = method == "sendrawtransaction";
        if (leaving) ++sent;
        if (leaving && cut == Cut::BeforeSending) return done({}, "Core RPC read failed (4): Socket operation timed out");
        QString error;
        const auto raw = post(QJsonDocument(QJsonObject{{"jsonrpc", "1.0"}, {"id", "send"}, {"method", method}, {"params", params}}).toJson(QJsonDocument::Compact), error);
        if (leaving && cut == Cut::AfterSending) return done({}, "Core RPC read failed (4): Socket operation timed out");
        if (!error.isEmpty()) return done({}, error);
        const auto reply = QJsonDocument::fromJson(raw).object();
        if (const auto fault = reply.value("error").toObject(); !fault.isEmpty())
            return done({}, QString("Core RPC error (%1): %2").arg(fault.value("code").toInt()).arg(fault.value("message").toString()));
        const auto exact = pgn::wallet::annotateExactRpcMoney(raw, "send", method, reply.value("result"));
        done(exact.value, exact.error);
    }
};

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir home;
    qputenv("PGN_HORIZON_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    if (argc < 3) return 2;
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    RealCore core{quint16(QByteArray(argv[1]).toUInt()), QByteArray(argv[2])};
    if (argc > 3) { folder = QString::fromLocal8Bit(argv[3]); QDir().mkpath(folder); }
    QMainWindow window;
    const auto ask = [&](const QString& method, const QJsonArray& params = {}) {
        QJsonValue result;
        core.answer(method, params, [&](QJsonValue value, QString error) { if (!error.isEmpty()) throw std::runtime_error(method.toStdString() + ": " + error.toStdString()); result = value; });
        return result;
    };
    try {
        NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
        const auto request = [&](const QString& method, const QJsonArray& params, auto done) { core.answer(method, params, done); };
        auto* panel = new WalletAccountPanel(request, [] { return true; }, &hub, true, false, nullptr);
        window.setCentralWidget(panel);
        window.resize(1440, 740);
        window.show();
        window.activateWindow();
        panel->refreshWallet();
        settle(100);
        const auto dialog = [] { return QApplication::activeModalWidget(); };
        const auto text = [](QWidget& root, const char* name) { return see<QLabel>(root, name)->text(); };
        const auto message = [&] { return visible(window, "pgn-wallet-send-message") ? text(window, "pgn-wallet-send-message") : QString(); };
        const auto notice = [&] { return visible(window, "pgn-wallet-lost-notice") ? static_cast<WalletNotice*>(see(window, "pgn-wallet-lost-notice"))->text() : QString(); };
        const auto available = [&] { return pgn::wallet::exactAtomicField(ask("getbalances").toObject().value("mine").toObject(), "trusted").value_or(-1); };
        const auto fill = [&](const char* name, const QString& words) { click(window, name); press(Qt::Key_A, Qt::ControlModifier); type(words); };
        const auto ready = [&] { until([&] { return text(window, "pgn-wallet-send-fee").contains("tPGN"); }, 3000, "the fee is known"); };
        const auto pay = [&] {
            ready();
            const auto fee = text(window, "pgn-wallet-send-fee");
            click(window, "pgn-wallet-review-payment");
            until([&] { return dialog() && see<QPushButton>(*dialog(), "pgn-wallet-review-send")->isEnabled(); }, 6000, "the review, and its delay");
            need(text(*dialog(), "pgn-wallet-review-fee") == fee, "the same fee in the review");
            click(*dialog(), "pgn-wallet-review-send");
            settle(200);
            return fee;
        };
        const auto start = available();
        std::cout << "WALLET has " << pgn::wallet::formatAtomicPgn(start).toStdString() << "\n";
        need(start > 0, "the disposable wallet has coins");
        const auto there = address(9), other = address(10);

        tab(window, "Send");
        fill("pgn-wallet-recipient", there);
        fill("pgn-wallet-amount", "1.5");
        auto fee = pay();
        std::cout << "PAID 1.5, fee " << fee.toStdString() << "\nSAYS " << message().toStdString() << "\n";
        need(message().startsWith("Payment sent"), "sent for real");
        auto txid = message().section(' ', -1);
        auto known = ask("gettransaction", {txid}).toObject();
        const auto feePaid = -pgn::wallet::exactAtomicField(known, "fee").value_or(1);
        need(pgn::wallet::formatAtomicPgn(feePaid) + " tPGN" == fee, "Core took the fee the review showed, to the last atom");
        need(available() == start - 15000000000LL - feePaid, "and the balance lost exactly the total");
        picture(window, "real-sent");

        fill("pgn-wallet-recipient", there);
        fill("pgn-wallet-amount", "2");
        click(window, "pgn-wallet-add-recipient");
        type(other);
        press(Qt::Key_Return);
        type("0.25");
        click(window, "pgn-wallet-fee-1");
        settle(200);
        fee = pay();
        std::cout << "TWO PEOPLE, lowest fee " << fee.toStdString() << "\nSAYS " << message().toStdString() << "\n";
        need(message().startsWith("Payment sent to 2 recipients"), "two people in one real payment, at the lowest fee");
        click(window, "pgn-wallet-fee-2");
        type("0.0001");
        fill("pgn-wallet-recipient", there);
        fill("pgn-wallet-amount", "0.5");
        fee = pay();
        std::cout << "CUSTOM fee " << fee.toStdString() << "\nSAYS " << message().toStdString() << "\n";
        need(message().startsWith("Payment sent"), "one's own fee");
        click(window, "pgn-wallet-fee-0");

        core.cut = RealCore::Cut::AfterSending;
        fill("pgn-wallet-recipient", there);
        fill("pgn-wallet-amount", "0.75");
        pay();
        panel->refreshWallet();
        until([&] { return notice().contains("did leave"); }, 3000, "the answer was lost, the payment is found");
        std::cout << "LOST, LEFT: " << notice().toStdString() << "\n";
        picture(window, "real-lost-but-left");
        core.cut = RealCore::Cut::BeforeSending;
        const auto kept = available();
        fill("pgn-wallet-recipient", there);
        fill("pgn-wallet-amount", "0.8");
        pay();
        need(message().contains("may have left"), "nothing is claimed");
        static_cast<WalletSendPage*>(see<QWidget>(window, "pgn-wallet-send-page"))->lostAfterSeconds = 0;
        core.cut = RealCore::Cut::None;
        for (int i = 0; i < 4 && !notice().contains("did not leave"); ++i) { panel->refreshWallet(); settle(150); }
        need(notice().contains("did not leave") && available() == kept, "the answer was lost, and no coin was taken");
        std::cout << "LOST, NOT LEFT: " << notice().toStdString() << "\n";
        picture(window, "real-lost-not-left");

        ask("encryptwallet", {"a test phrase"});
        panel->refreshWallet();
        settle(200);
        auto* page = static_cast<WalletSendPage*>(see<QWidget>(window, "pgn-wallet-send-page"));
        QStringList given{"not this", "a test phrase"};
        page->askPassphrase = [&](const QString&) { return given.isEmpty() ? QString{} : given.takeFirst(); };
        fill("pgn-wallet-recipient", there);
        fill("pgn-wallet-amount", "0.1");
        pay();
        until([&] { return message().startsWith("Payment sent"); }, 5000, "paid by the encrypted wallet, after a wrong passphrase; says: " + message().toStdString());
        need(given.isEmpty(), "asked twice");
        std::cout << "ENCRYPTED: paid\n";

        fill("pgn-wallet-recipient", there);
        click(window, "pgn-wallet-max");
        given = {"a test phrase"};
        fee = pay();
        std::cout << "MAX, fee " << fee.toStdString() << "\nSAYS " << message().toStdString() << "\n";
        need(message().startsWith("Payment sent") && available() == 0, "Max leaves exactly nothing");
        picture(window, "real-max");
        tab(window, "History");
        settle(100);
        picture(window, "real-history");
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (after " << checks << " checks)\n";
        try { picture(window, "FAILED"); } catch (...) {}
        std::cerr.flush();
        std::_Exit(1);
    }
    std::cout << "PASS " << checks << " checks with a real disposable Core: " << core.sent << " payments given to it\n";
}
