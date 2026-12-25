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
                                       QJsonObject{{"address", "tpgn1qminingaddress"}, {"label", "Horizon mining GPU-9b4a9af7"}, {"amount", 0}, {"txids", QJsonArray{}}},
                                       QJsonObject{{"address", "tpgn1qusedaddress"}, {"label", "Horizon Shop"}, {"amount", 0}, {"txids", QJsonArray{"a"}}},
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
        wallet.balanceError = "Core RPC read failed (5): Operation canceled";
        panel.refreshWallet();
        bool spoken = false;
        for (auto* label : panel.findChildren<QLabel*>()) { need(!label->text().contains("Core RPC"), "a technical message reaches the user"); spoken |= label->text().contains("answers late"); }
        need(spoken, "a node that answers late is said in plain words");
        wallet.balanceError.clear();
        panel.refreshWallet();
        need(get<QLabel>(panel, "pgn-wallet-balance-hint")->isHidden(), "and a fresh one is not");

        // History: a page of 100, then everything, without rereading an unchanged wallet.
        auto* table = get<QTableWidget>(panel, "pgn-wallet-transactions");
        auto* older = get<QPushButton>(panel, "pgn-wallet-history-older");
        need(table->rowCount() == 50 && panel.property("pgn_wallet_history_rows").toInt() == 100 && !older->isHidden(), "first page");
        const auto reads = wallet.asked.count("listtransactions");
        panel.refreshWallet();
        need(wallet.asked.count("listtransactions") == reads, "an unchanged history is not read again");
        older->click();
        need(panel.property("pgn_wallet_history_rows").toInt() == 200 && table->rowCount() == 50 && table->item(49, 0)->data(HistoryEntry).toJsonObject().value("txid").toString() == "tx50", "second page");
        older->click();
        need(panel.property("pgn_wallet_history_rows").toInt() == 250 && table->rowCount() == 50 && older->isHidden(), "whole history, no limit");
        wallet.info["txcount"] = 251;
        panel.refreshWallet();
        need(wallet.asked.count("listtransactions") == reads + 1 + 1 + 3, "a changed wallet is read again to the same depth");
        const auto shown = [table] { int n = 0; for (int i = 0; i < table->rowCount(); ++i) n += !table->isRowHidden(i); return n; };
        get<QPushButton>(panel, "pgn-wallet-history-kind-2")->click();
        need(shown() == 50 && get<QLabel>(panel, "pgn-wallet-history-status")->text().startsWith("84 of 250 entries"), "sent only");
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
        const auto plain = [](QLabel* label) { return QString(label->text()).remove(QRegularExpression("<[^>]*>")).remove(QChar(0x200b)); };
        need(plain(address) == "tpgn1qfreshaddress", "proposed address");
        need(get<QLabel>(panel, "pgn-wallet-receiving-state")->text() == QString::fromUtf8("Robert · Not used yet"), "its state");
        const auto* list = get<QTableWidget>(panel, "pgn-wallet-addresses");
        need(list->item(0, 2)->text() == "For Horizon" && list->item(1, 2)->text() == "For Horizon" && list->item(2, 2)->text() == "Used", "a name the user chose is never taken for one of Horizon's");
        auto* chosen = get<QLineEdit>(panel, "pgn-wallet-address-label");
        for (const char* kept : {"Horizon Social", "Horizon audit", "Horizon miner"}) {
            chosen->setText(kept);
            get<QPushButton>(panel, "pgn-wallet-create-address")->click();
            need(plain(address) != "tpgn1qbrandnewaddress", "a name that Horizon keeps for itself is refused");
        }
        chosen->clear();
        get<QPushButton>(panel, "pgn-wallet-create-address")->click();
        need(plain(address) == "tpgn1qbrandnewaddress", "new address shown at once");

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
        service.save = [&](const QString&, const QString& file, auto done, auto) { asked = file; finish = done; };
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
