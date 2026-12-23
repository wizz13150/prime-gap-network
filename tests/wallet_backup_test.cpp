#include "wallet/core_runtime.h"
#include "wallet/setup_deployment.h"
#include "wallet/wallet_backup.h"
#include <QCoreApplication>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <iostream>
#include <stdexcept>

// Without argument: the rules of a PGN Core wallet backup (name, place, content, journal), no Core.
// With a JSON configuration: the same runtime as Horizon with a disposable Core, in a folder of its own, without peers:
// a wallet is created, backed up, then opened again from the copy alone.
using namespace pgn::wallet;
static int checks = 0;
static void need(bool okay, const char* what)
{
    ++checks;
    if (!okay) throw std::runtime_error(std::string("wallet backup: ") + what);
}
static void rules()
{
    QTemporaryDir temp;
    const QDir root(temp.path());
    need(root.mkpath("Core/testnet/wallets") && root.mkpath("Backups"), "folders");
    const auto at = QDateTime(QDate(2026, 12, 23), QTime(21, 5, 9));
    need(walletBackupFileName("PGN", "test", at) == "PGN-Core-wallet_PGN_testnet_2026-12-23_210509.dat", "name");
    need(walletBackupFileName({}, "main", at) == "PGN-Core-wallet_default_mainnet_2026-12-23_210509.dat", "default name");
    need(walletBackupFileName("C:/some where/Été 1", "test", at) == "PGN-Core-wallet_-t-1_testnet_2026-12-23_210509.dat", "safe name");
    const QStringList active{root.filePath("Core"), QString{}};
    const auto place = [&](const QString& file) { return walletBackupDestinationError(file, active); };
    need(place(root.filePath("Backups/a.dat")).isEmpty(), "good place");
    need(!place({}).isEmpty() && !place("a.dat").isEmpty() && !place(root.filePath("Backups/a.txt")).isEmpty(), "bad names");
    need(!place(root.filePath("Missing/a.dat")).isEmpty(), "missing folder");
    need(!place(root.filePath("Core/a.dat")).isEmpty() && !place(root.filePath("Core/testnet/wallets/a.dat")).isEmpty(), "Core's folders");
    need(place(root.filePath("Core2.dat")).isEmpty(), "a neighbour of Core's folder is not Core's folder");
    QFile text(root.filePath("Backups/kept.dat"));
    need(text.open(QIODevice::WriteOnly) && text.write("not a wallet") > 0, "text file");
    text.close();
    need(place(text.fileName()).contains("never replaces"), "an existing file is never replaced");
    need(!walletBackupContentError(text.fileName()).isEmpty(), "text is not a wallet");
    const auto good = root.filePath("Backups/good.dat");
    sqlite3* database = nullptr;
    need(sqlite3_open(good.toUtf8().constData(), &database) == SQLITE_OK, "database");
    sqlite3_exec(database, "CREATE TABLE main(key BLOB PRIMARY KEY NOT NULL, value BLOB NOT NULL)", nullptr, nullptr, nullptr);
    need(walletBackupContentError(good).contains("no wallet record"), "an empty wallet table is refused");
    sqlite3_exec(database, "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<3000) INSERT INTO main SELECT i, randomblob(200) FROM n", nullptr, nullptr, nullptr);
    sqlite3_close(database);
    need(walletBackupContentError(good).isEmpty(), "a whole database is accepted");
    QFile damaged(good);
    need(damaged.open(QIODevice::ReadWrite) && damaged.resize(damaged.size() / 2), "cut");
    damaged.close();
    need(!walletBackupContentError(good).isEmpty(), "a cut copy is refused");
    const auto journal = root.filePath("wallet-backups.json");
    need(!lastWalletBackup(journal, "g", "PGN"), "no backup yet");
    need(recordWalletBackup(journal, "g", "PGN", {at, "one"}) && recordWalletBackup(journal, "g", {}, {at, "two"}) &&
         recordWalletBackup(journal, "h", "PGN", {at, "three"}) && recordWalletBackup(journal, "g", "PGN", {at.addDays(1), "four"}), "journal");
    need(lastWalletBackup(journal, "g", "PGN")->file == "four" && lastWalletBackup(journal, "g", "PGN")->at == at.addDays(1), "latest");
    need(lastWalletBackup(journal, "g", {})->file == "two" && lastWalletBackup(journal, "h", "PGN")->file == "three", "one per wallet and network");
    need(!lastWalletBackup(journal, "h", {}), "never another wallet's date");
}
static void core(QCoreApplication& app, const QJsonObject& config)
{
    const auto runtimeDirectory = config.value("runtime_directory").toString(), data = config.value("data_directory").toString(),
               asset = config.value("application_root").toString(), outside = config.value("backup_directory").toString();
    QDir().mkpath(asset);
    QDir().mkpath(outside);
    const auto deployment = selectedWalletDeployment(config.value("deployment").toObject(), {data, "disposable", false}, asset);
    need(deployment.error.isEmpty(), deployment.error.toUtf8().constData());
    need(publishWalletSetup(runtimeDirectory, deployment).isEmpty(), "setup");
    CoreRuntime runtime(asset, nullptr, true, runtimeDirectory);
    QString status;
    bool ready = false, stopped = false;
    runtime.onStatus = [&](const QString& text) { status = text; };
    runtime.onReady = [&](qint64) { ready = true; };
    runtime.onStopped = [&] { stopped = true; };
    const auto wait = [&](auto done, int seconds, const char* what) {
        for (int i = 0; i < seconds * 50 && !done(); ++i) { QEventLoop loop; QTimer::singleShot(20, &loop, &QEventLoop::quit); loop.exec(); }
        if (!done()) std::cerr << status.toStdString() << "\n";
        need(done(), what);
    };
    const auto ask = [&](auto start, const char* what) {
        bool answered = false; QJsonValue value; QString error;
        start([&](QJsonValue v, QString e) { value = v; error = e; answered = true; });
        wait([&] { return answered; }, 60, what);
        return QPair{value, error};
    };
    const auto request = [&](const QString& method, const QJsonArray& params) {
        return ask([&](auto done) { runtime.walletRequest(method, params, done); }, "answer");
    };
    runtime.launch();
    wait([&] { return ready && runtime.walletManager()->ready() && !runtime.walletManager()->busy(); }, 60, "Core ready");
    try {
        auto [address, error] = request("getnewaddress", {"backup fixture", "bech32"});
        need(error.isEmpty() && address.isString(), "address");
        const auto info = ask([&](auto done) { runtime.readOpenWallet("disposable", done); }, "info");
        need(info.second.isEmpty() && info.first.toObject().value("private_keys_enabled").toBool(), "the dialog can read the wallet");
        need(!ask([&](auto done) { runtime.readOpenWallet("absent", done); }, "absent").second.isEmpty(), "a closed wallet is refused");
        const auto save = [&](const QString& file) { return ask([&](auto done) { runtime.backupWallet("disposable", file, done); }, "backup"); };
        const auto file = QDir(outside).filePath(walletBackupFileName("disposable", runtime.chainName(), QDateTime::currentDateTime()));
        const auto copy = save(file);
        need(copy.second.isEmpty(), copy.second.toUtf8().constData());
        need(copy.first.toObject().value("file") == file && QFileInfo(file).size() == copy.first.toObject().value("size").toInteger(), "copy reported");
        need(walletBackupContentError(file).isEmpty(), "copy is a wallet");
        need((QFileInfo(file).permissions() & (QFile::ReadOther | QFile::ReadGroup)) == 0, "copy closed to other users");
        need(QDir(outside).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size() == 1, "no temporary file left");
        need(lastWalletBackup(runtime.walletBackupJournal(), runtime.networkGenesis(), "disposable")->file == file, "journal");
        need(save(file).second.contains("already exists") && !save(QDir(data).filePath("x.dat")).second.isEmpty(), "refusals");
        need(request("getwalletinfo", {}).second.isEmpty(), "the wallet still answers after its backup");
        // Core only tells the fee of a payment it can fund: this wallet is empty, and the refusal is said in its words.
        const auto plan = request("walletcreatefundedpsbt", {QJsonArray{}, QJsonArray{QJsonObject{{address.toString(), "1.0000000000"}}}, 0, QJsonObject{}, false});
        std::cout << "FEE_WITHOUT_COINS " << plan.second.toStdString() << "\n";
        need(plan.second.contains("Insufficient funds"), "fee preview refusal");
        // The .dat file as it is, then in a folder of its own named wallet.dat: what a user does to use the copy.
        auto* manager = runtime.walletManager();
        manager->open(file);
        wait([&] { return !manager->busy(); }, 60, "open file");
        std::cout << "OPEN_FILE " << manager->message().toStdString() << "\n";
        const auto folder = QDir(outside).filePath("restored");
        need(QDir().mkpath(folder) && QFile::copy(file, folder + "/wallet.dat"), "folder");
        manager->open(folder);
        wait([&] { return !manager->busy(); }, 60, "open folder");
        const auto restored = QFileInfo(folder).canonicalFilePath();
        std::cout << "OPEN_FOLDER " << manager->message().toStdString() << "\n";
        need(manager->isLoaded(restored), "the copy opens");
        manager->select(restored);
        wait([&] { return !manager->busy() && manager->displayWallet() == restored; }, 60, "select");
        const auto owned = request("getaddressinfo", {address.toString()});
        need(owned.first.toObject().value("ismine").toBool() && owned.first.toObject().value("solvable").toBool(), "the copy owns the address");
        need(owned.first.toObject().value("labels").toArray().contains("backup fixture"), "the copy has the label");
    } catch (...) {
        runtime.stop();
        for (int i = 0; i < 1500 && !stopped; ++i) { app.processEvents(); QThread::msleep(20); }
        throw;
    }
    runtime.stop();
    wait([&] { return stopped; }, 60, "clean stop");
}
int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        if (argc == 1) rules();
        else {
            QFile input(QString::fromLocal8Bit(argv[1]));
            if (!input.open(QIODevice::ReadOnly)) return 3;
            core(app, QJsonDocument::fromJson(input.readAll()).object());
        }
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << "\n";
        return 1;
    }
    std::cout << "PASS " << checks << (argc == 1 ? " wallet backup rules\n" : " checks: real disposable Core, backup, restore from the copy alone\n");
}
