#include "ui/network_metrics_view.h"
#include "ui/wallet_account_panel.h"
#include "ui/wallet_backup_dialog.h"
#include "ui/wallet_history_view.h"
#include "wallet_human.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QRegularExpression>
#include <QTableWidget>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QThread>
#include <iostream>
#include <stdexcept>

// The displayed wallet with a wallet made of fake answers: which wallet it says it is, the payment that leaves only
// after its review, the address it proposes, the whole history, and the backup window. No Core, no key, no network.
using namespace pgn::ui;
static int checks = 0;
static void need(bool okay, const char* what)
{
    ++checks;
    if (!okay) throw std::runtime_error(std::string("wallet panel: ") + what);
}
// Amounts as the runtime gives them: whole atoms, beside the numbers of the answer.
static QJsonObject exact(const QJsonObject& fields) { return {{"_pgn_atomic", fields}}; }
struct FakeWallet {
    QStringList asked;
    QList<QJsonArray> sent;
    QJsonObject info{{"walletname", "PGN"}, {"txcount", 250}, {"private_keys_enabled", true},
                     {"lastprocessedblock", QJsonObject{{"hash", "tip1"}, {"height", 900}}}};
    QJsonArray entries;
    QString feeError, sendError, balanceError;
    WalletAccountRequest request()
    {
        return [this](const QString& method, const QJsonArray& params, auto done) {
            asked.append(method);
            if (method == "getwalletinfo") return done(info, {});
            if (method == "getbalances" && !balanceError.isEmpty()) return done({}, balanceError);
            if (method == "getbalances")
                return done(QJsonObject{{"mine", exact({{"trusted", "1005000000000"}, {"untrusted_pending", "0"}, {"immature", "400000000000"}})}}, {});
            if (method == "listtransactions") {
                QJsonArray page;
                const int count = params[1].toInt(), skip = params[2].toInt();
                for (int i = skip; i < std::min<int>(entries.size(), skip + count); ++i) page.append(entries[i]);
                return done(page, {});
            }
            if (method == "listreceivedbyaddress")
                return done(QJsonArray{QJsonObject{{"address", "tpgn1qinternaladdress"}, {"label", "Horizon Public Name"}, {"amount", 0}, {"txids", QJsonArray{}}},
                                       QJsonObject{{"address", "tpgn1qusedaddress"}, {"label", "Shop"}, {"amount", 0}, {"txids", QJsonArray{"a"}}},
                                       QJsonObject{{"address", "tpgn1qfreshaddress"}, {"label", "Robert"}, {"amount", 0}, {"txids", QJsonArray{}}}}, {});
            if (method == "validateaddress") return done(QJsonObject{{"isvalid", params[0] == human::address(1)}}, {});
            if (method == "walletcreatefundedpsbt")
                return feeError.isEmpty() ? done(exact({{"fee", "1000000"}}), {}) : done({}, feeError);
            if (method == "sendtoaddress") { sent.append(params); return sendError.isEmpty() ? done(QString(64, 'd'), {}) : done({}, sendError); }
            if (method == "getnewaddress") return done("tpgn1qbrandnewaddress", {});
            done({}, "Unexpected " + method);
        };
    }
};
template <class T> static T* get(QWidget& root, const char* name)
{
    auto* found = root.findChild<T*>(name);
    if (!found) throw std::runtime_error(std::string("missing ") + name);
    return found;
}
static void wait(const std::function<bool()>& done, int milliseconds, const char* what)
{
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < milliseconds) { QApplication::processEvents(QEventLoop::AllEvents, 20); QThread::msleep(5); }
    need(done(), what);
}
int main(int argc, char** argv)
{
    QTemporaryDir home; // the address book and the payments of the test
    qputenv("PGN_HORIZON_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    const auto good = human::address(1);
    try {
        FakeWallet wallet;
        for (int i = 0; i < 250; ++i)
            wallet.entries.append(QJsonObject{{"category", i % 3 == 0 ? "send" : i % 3 == 1 ? "receive" : "immature"}, {"_pgn_atomic", QJsonObject{{"amount", i % 3 == 0 ? "-10000000000" : "10000000000"}}},
                {"time", 1794060475 + i}, {"txid", QString("tx%1").arg(i)}, {"vout", 0}, {"address", QString("tpgn1qaddress%1").arg(i)},
                {"confirmations", i % 3 == 2 ? 7 : 300}, {"blockhash", "block" + QString::number(i)}});
        NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
        WalletAccountPanel panel(wallet.request(), [] { return true; }, &hub, true, false, nullptr);
        QString shownBlock, backedUp = "none";
        panel.onShowBlock = [&](const QString& hash) { shownBlock = hash; };
        panel.onBackup = [&](const QString& name) { backedUp = name; };
        QString last;
        panel.lastBackup = [&](const QString&) { return last; };
        panel.setMiningWalletPresent(true);
        panel.resize(1400, 740);
        panel.show();
        panel.refreshWallet();
        app.processEvents();

        // Which wallet, how it is protected, and that its backup is not the Mining wallet's.
        need(get<QLabel>(panel, "pgn-wallet-title")->text() == QString::fromUtf8("PGN Core wallet · PGN"), "title");
        need(get<QLabel>(panel, "pgn-wallet-protection")->text() == "Not encrypted", "protection");
        auto* about = get<QLabel>(panel, "pgn-wallet-about");
        need(about->text().contains("Mining rewards go to your Mining wallet, which a backup of this wallet doesn't contain") && about->text().contains("No backup made"), "about Core");
        last = "2026-12-23 21:05";
        panel.presentIdentity();
        need(about->text().contains("Last backup: 2026-12-23 21:05"), "last backup");
        auto* backup = get<QPushButton>(panel, "pgn-wallet-back-up");
        need(backup->isVisible(), "backup offered");
        backup->click();
        need(backedUp == "PGN", "backup of the displayed wallet");
        need(get<QLabel>(panel, "pgn-wallet-balance-available")->text().contains(".5000000000 tPGN"), "exact balance");
        need(get<QLabel>(panel, "pgn-wallet-balance-hint")->isHidden(), "no hint on good balances");

        wallet.balanceError = "Core RPC error (-28): Loading wallet";
        panel.refreshWallet();
        need(get<QLabel>(panel, "pgn-wallet-balance-hint")->text().startsWith("Last known balance"), "an old balance is called old");
        wallet.balanceError.clear();
        panel.refreshWallet();
        need(get<QLabel>(panel, "pgn-wallet-balance-hint")->isHidden(), "and a fresh one is not");

        // History: a page of 100, then everything, without rereading an unchanged wallet.
        auto* table = get<QTableWidget>(panel, "pgn-wallet-transactions");
        auto* older = get<QPushButton>(panel, "pgn-wallet-history-older");
        need(table->rowCount() == 100 && !older->isHidden(), "first page");
        const auto reads = wallet.asked.count("listtransactions");
        panel.refreshWallet();
        need(wallet.asked.count("listtransactions") == reads, "an unchanged history is not read again");
        older->click();
        need(table->rowCount() == 200, "second page");
        older->click();
        need(table->rowCount() == 250 && older->isHidden(), "whole history, no limit");
        wallet.info["txcount"] = 251;
        panel.refreshWallet();
        need(wallet.asked.count("listtransactions") == reads + 1 + 1 + 3, "a changed wallet is read again to the same depth");
        const auto shown = [table] { int n = 0; for (int i = 0; i < table->rowCount(); ++i) n += !table->isRowHidden(i); return n; };
        get<QPushButton>(panel, "pgn-wallet-history-kind-2")->click();
        need(shown() == 84, "sent only");
        get<QPushButton>(panel, "pgn-wallet-history-kind-0")->click();
        get<QLineEdit>(panel, "pgn-wallet-history-search")->setText("ADDRESS247");
        need(shown() == 1, "search");
        need(get<QLabel>(panel, "pgn-wallet-entry-amount")->text() == "+1.0000000000 tPGN", "detail follows the search");
        get<QPushButton>(panel, "pgn-wallet-show-block")->click();
        need(shownBlock == "block247", "block of the entry");
        get<QLineEdit>(panel, "pgn-wallet-history-search")->setText("nothing like this");
        need(shown() == 0 && get<QLabel>(panel, "pgn-wallet-history-empty")->text().startsWith("Nothing matches"), "no match is said");
        get<QLineEdit>(panel, "pgn-wallet-history-search")->clear();

        // Receive: the proposed address is unused and is not one of Horizon's own.
        auto* address = get<QLabel>(panel, "pgn-wallet-receiving-address");
        const auto plain = [](QLabel* label) { return QString(label->text()).remove(QRegularExpression("<[^>]*>")).remove(' '); };
        need(plain(address) == "tpgn1qfreshaddress", "proposed address");
        need(get<QLabel>(panel, "pgn-wallet-receiving-state")->text() == QString::fromUtf8("Robert · Not used yet"), "its state");
        get<QPushButton>(panel, "pgn-wallet-create-address")->click();
        need(plain(address) == "tpgn1qbrandnewaddress", "new address shown at once");

        // Send: nothing leaves before the review is confirmed; the review counts down and Cancel is its default.
        auto* recipient = get<QLineEdit>(panel, "pgn-wallet-recipient");
        auto* amount = get<QLineEdit>(panel, "pgn-wallet-amount");
        auto* send = get<QPushButton>(panel, "pgn-wallet-review-payment");
        auto* available = get<QLabel>(panel, "pgn-wallet-send-available");
        auto* message = get<QLabel>(panel, "pgn-wallet-send-message");
        need(!send->isEnabled(), "nothing to review");
        amount->setText("2.5");
        recipient->setText("tpgn1qwrong");
        need(!send->isEnabled(), "not before the check");
        wait([&] { return get<QLabel>(panel, "pgn-wallet-recipient-state")->text().startsWith("Not an address"); }, 2000, "wrong address said");
        need(!send->isEnabled(), "wrong address");
        recipient->setText(good);
        wait([&] { return send->isEnabled(); }, 2000, "good payment");
        for (const char* bad : {"2,5", "0", "-1", "1e3", "100.5000000001", "1.00000000001", "abc"}) {
            amount->setText(bad);
            need(!send->isEnabled() && !available->text().startsWith("Available"), "bad amount");
        }
        amount->setText("2.5");
        const auto review = [&] { return panel.findChild<WalletPaymentReview*>("pgn-wallet-review"); };
        const auto closed = [&] { return !review(); };
        send->click();
        wait([&] { return review() != nullptr; }, 1000, "review opens");
        need(!send->isEnabled(), "one review at a time");
        need(get<QPushButton>(*review(), "pgn-wallet-review-cancel")->isDefault() && !get<QPushButton>(*review(), "pgn-wallet-review-send")->isEnabled(), "Cancel first");
        need(plain(get<QLabel>(*review(), "pgn-wallet-review-recipient")) == good, "whole address");
        need(get<QLabel>(*review(), "pgn-wallet-review-fee")->text() == "About 0.0001000000 tPGN" && get<QLabel>(*review(), "pgn-wallet-review-total")->text() == "About 2.5001000000 tPGN", "fee and total");
        need(get<QLabel>(*review(), "pgn-wallet-review-wallet")->text() == QString::fromUtf8("PGN Core wallet · PGN"), "wallet that pays");
        get<QPushButton>(*review(), "pgn-wallet-review-cancel")->click();
        wait(closed, 1000, "review closes");
        need(wallet.sent.isEmpty() && send->isEnabled() && recipient->text() == good, "cancelled: nothing left, the form is kept");
        send->click();
        wait([&] { return review() != nullptr; }, 1000, "review again");
        panel.resetDisplayedWallet();
        wait(closed, 1000, "another wallet closes the review");
        need(wallet.sent.isEmpty(), "nothing left from the other wallet");
        recipient->setText(good);
        amount->setText("2.5");
        wait([&] { return send->isEnabled(); }, 2000, "ready again");
        send->click();
        wait([&] { return review() && get<QPushButton>(*review(), "pgn-wallet-review-send")->isEnabled(); }, 5000, "Send opens after its delay");
        wallet.sendError = "Connection to Core timed out";
        get<QPushButton>(*review(), "pgn-wallet-review-send")->click();
        wait([&] { return message->text().contains("may still have left"); }, 1000, "a lost answer is not called a failure");
        need(wallet.sent.size() == 1 && wallet.sent[0] == QJsonArray({good, "2.5000000000"}), "exactly what was reviewed");
        wait([&] { return closed() && send->isEnabled(); }, 1000, "form open again");
        wallet.sendError.clear();
        send->click();
        // The first one may have left: a second one needs a word from the user.
        wait([&] { return review() != nullptr; }, 1000, "second review");
        get<QCheckBox>(*review(), "pgn-wallet-review-again")->click();
        wait([&] { return review() && get<QPushButton>(*review(), "pgn-wallet-review-send")->isEnabled(); }, 5000, "second delay");
        get<QPushButton>(*review(), "pgn-wallet-review-send")->click();
        wait([&] { return message->text() == "Payment sent. Transaction " + QString(64, 'd'); }, 1000, "sent");
        need(recipient->text().isEmpty() && amount->text().isEmpty() && wallet.sent.size() == 2, "sent once, form cleared");
        wait(closed, 1000, "closed");
        wallet.feeError = "Core RPC error (-4): Insufficient funds";
        recipient->setText(good);
        amount->setText("100.5");
        wait([&] { return send->isEnabled(); }, 2000, "whole balance");
        send->click();
        wait([&] { return message->text().contains("doesn't cover this amount and its network fee"); }, 1000, "fee not covered");
        need(!review() && wallet.sent.size() == 2, "no review without its fee");
        // A Core without the fee command still pays, and the review says the fee isn't known.
        wallet.feeError = "Core RPC error (-32601): Method not found";
        amount->setText("1");
        send->click();
        wait([&] { return review() != nullptr; }, 1000, "review without a fee");
        need(get<QLabel>(*review(), "pgn-wallet-review-fee")->text() == "Calculated by the wallet when it sends" && !review()->findChild<QLabel*>("pgn-wallet-review-total"), "unknown fee is not invented");
        review()->reject();
        wait(closed, 1000, "closed");

        // The Mining wallet: its own name, no backup button, no false alarm about a sum it doesn't read.
        WalletAccountRequest mining = [](const QString& method, const QJsonArray&, auto done) {
            if (method == "getwalletinfo") return done(QJsonObject{{"payment_pending", false}}, {});
            if (method == "getbalances") return done(QJsonObject{{"mine", exact({{"trusted", "30000000000"}, {"immature", "0"}})}}, {});
            if (method == "listreceivedbyaddress") return done(QJsonArray{QJsonObject{{"address", "tpgn1qmining"}, {"_pgn_atomic", QJsonObject{{"amount", "30000000000"}}}}}, {});
            done(QJsonArray{}, {});
        };
        panel.selectProvider(mining, [] { return true; }, true);
        need(get<QLabel>(panel, "pgn-wallet-title")->text() == "Mining wallet" && !backup->isVisible(), "mining wallet named, no Core backup");
        need(about->text().contains("A backup of the PGN Core wallet doesn't contain this wallet"), "said on the mining side too");
        need(get<QLabel>(panel, "pgn-wallet-balance-hint")->isHidden() && get<QLabel>(panel, "pgn-wallet-balance-available")->text().contains(">3<"), "no false alarm");
        need(get<QLabel>(panel, "pgn-wallet-balance-pending")->isHidden(), "no pending sum shown as unknown");
        need(!get<QLabel>(panel, "pgn-wallet-confirmed-only")->isHidden(), "it says that only confirmed payments count");
        need(get<QPushButton>(panel, "pgn-wallet-create-address")->parentWidget()->isHidden(), "one address only");
        need(plain(address) == "tpgn1qmining" && table->rowCount() == 0, "nothing of the other wallet stays");

        // The backup window: warns, never closes during the copy, says where the file is.
        QTemporaryDir temp;
        WalletBackupService service;
        QJsonObject info{{"walletname", "PGN"}, {"private_keys_enabled", true}};
        std::function<void(QJsonValue, QString)> finish;
        QString asked;
        int saved = 0;
        service.read = [&](const QString&, auto done) { done(info, {}); };
        service.save = [&](const QString&, const QString& file, auto done) { asked = file; finish = done; };
        service.chain = "test";
        service.miningWallet = true;
        service.choose = [&](QWidget*, const QString& suggested) { return temp.filePath(QFileInfo(suggested).completeBaseName()); };
        service.saved = [&] { ++saved; };
        QPointer<WalletBackupDialog> dialog = new WalletBackupDialog(service, "PGN", &panel);
        dialog->open();
        need(!get<QLabel>(*dialog, "pgn-wallet-backup-mining")->isHidden() && get<QLabel>(*dialog, "pgn-wallet-backup-mining")->text().contains("Mining wallet is not in this file"), "mining warning");
        need(get<QLabel>(*dialog, "pgn-wallet-backup-protection")->text().contains("isn't encrypted"), "unencrypted warning");
        get<QPushButton>(*dialog, "pgn-wallet-backup-save")->click();
        need(asked.endsWith(".dat") && QFileInfo(asked).fileName().startsWith("PGN-Core-wallet_PGN_testnet_"), "name and .dat");
        dialog->reject();
        need(dialog && dialog->isVisible(), "stays open during the copy");
        finish({}, "No backup was saved. The disk is full.");
        need(get<QLabel>(*dialog, "pgn-wallet-backup-status")->text().contains("disk is full") && saved == 0 && get<QPushButton>(*dialog, "pgn-wallet-backup-save")->isEnabled(), "failure is said, never success");
        get<QPushButton>(*dialog, "pgn-wallet-backup-save")->click();
        finish(QJsonObject{{"file", asked}, {"size", 4096}, {"same_drive", true}}, {});
        need(get<QLabel>(*dialog, "pgn-wallet-backup-title")->text() == "Backup saved" && saved == 1 &&
             get<QLabel>(*dialog, "pgn-wallet-backup-advice")->text().contains("same drive as the wallet") && !get<QLabel>(*dialog, "pgn-wallet-backup-mining")->isHidden(), "result");
        dialog->reject();
        wait([&] { return dialog.isNull(); }, 1000, "closed at the end");
        info["unlocked_until"] = 0;
        dialog = new WalletBackupDialog(service, "PGN", &panel);
        need(get<QLabel>(*dialog, "pgn-wallet-backup-protection")->text().contains("asks for the passphrase"), "encrypted wallet");
        delete dialog;
        info = {{"walletname", "PGN"}, {"private_keys_enabled", false}};
        dialog = new WalletBackupDialog(service, "PGN", &panel);
        need(get<QLabel>(*dialog, "pgn-wallet-backup-protection")->isHidden(), "a watch-only file has no key to protect");
        delete dialog;
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (check " << checks << ")\n";
        return 1;
    }
    std::cout << "PASS " << checks << " wallet panel checks: identity, balances, reviewed payment, addresses, whole history, backup window\n";
}
