#pragma once
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QString>
#include <QStringList>
#include <optional>
#include <sqlite3.h>

// A backup of a PGN Core wallet: Core itself writes the copy (backupwallet, a consistent SQLite backup made while the
// wallet stays open), Horizon only chooses a safe place, checks the result and gives it its final name.
// It never holds the Mining wallet, whose key is not a Core wallet.
namespace pgn::wallet {

inline QString walletBackupFileName(const QString& wallet, const QString& chain, const QDateTime& local)
{
    auto name = wallet.isEmpty() ? QStringLiteral("default") : QFileInfo(wallet).fileName();
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]+")), QStringLiteral("-"));
    return QStringLiteral("PGN-Core-wallet_%1_%2_%3.dat")
        .arg(name.left(64), chain == "main" ? QStringLiteral("mainnet") : QStringLiteral("testnet"),
             local.toString(QStringLiteral("yyyy-MM-dd_HHmmss")));
}

// Empty when the file may be written there. `active` are the folders Core works in: a copy left among them would be
// listed as a wallet, or lost with them.
inline QString walletBackupDestinationError(const QString& destination, const QStringList& active)
{
    const QFileInfo file(destination);
    if (destination.isEmpty() || !file.isAbsolute()) return QStringLiteral("Choose a file in an existing folder.");
    if (file.suffix().compare(QStringLiteral("dat"), Qt::CaseInsensitive) != 0)
        return QStringLiteral("The name of a wallet backup ends with .dat.");
    if (file.exists() || file.isSymLink())
        return QStringLiteral("A file with this name already exists. Choose another name: Horizon never replaces a backup.");
    const QFileInfo folder(file.absolutePath());
    if (!folder.isDir()) return QStringLiteral("This folder doesn't exist.");
    const auto place = folder.canonicalFilePath();
#ifdef Q_OS_WIN
    constexpr auto Case = Qt::CaseInsensitive;
#else
    constexpr auto Case = Qt::CaseSensitive;
#endif
    for (const auto& directory : active) {
        const auto root = directory.isEmpty() ? QString{} : QFileInfo(directory).canonicalFilePath();
        if (root.isEmpty()) continue;
        if (place.compare(root, Case) == 0 || place.startsWith(root.endsWith('/') ? root : root + '/', Case))
            return QStringLiteral("This folder belongs to PGN Core. Choose another one, best on another drive.");
    }
    return {};
}

// Opens the copy read-only and checks that it is a whole wallet database. Slow on a large wallet: never call it on the
// window's thread. Empty when the copy is good.
inline QString walletBackupContentError(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.read(16) != QByteArray("SQLite format 3\0", 16))
        return QStringLiteral("Core did not write a wallet file.");
    file.close();
    sqlite3* database = nullptr;
    QString error = QStringLiteral("The copy could not be opened.");
    if (sqlite3_open_v2(path.toUtf8().constData(), &database, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
        bool inUse = false;
        const auto single = [database, &inUse](const char* query) {
            sqlite3_stmt* statement = nullptr;
            QByteArray value;
            if (sqlite3_prepare_v2(database, query, -1, &statement, nullptr) == SQLITE_OK &&
                sqlite3_step(statement) == SQLITE_ROW)
                value = reinterpret_cast<const char*>(sqlite3_column_text(statement, 0));
            const int answer = sqlite3_errcode(database) & 0xff;
            inUse = inUse || answer == SQLITE_BUSY || answer == SQLITE_LOCKED;
            sqlite3_finalize(statement);
            return value;
        };
        const bool whole = single("PRAGMA integrity_check") == "ok";
        // Core keeps the file of an open wallet to itself: nothing could be read, which says nothing of its state.
        if (inUse) error = QStringLiteral("The copy is in use.");
        else if (!whole) error = QStringLiteral("The copy is damaged.");
        // Core keeps every record of a wallet in one table named main.
        else if (single("SELECT count(*) FROM main").toLongLong() < 1) error = QStringLiteral("The copy holds no wallet record.");
        else error.clear();
    }
    sqlite3_close(database);
    return error;
}

// The backups Horizon made: when and where, per network and wallet. No key and no amount.
struct WalletBackupRecord {
    QDateTime at;
    QString file;
};
inline QJsonArray walletBackupRecords(const QString& journal)
{
    QFile file(journal);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) return {};
    const auto object = QJsonDocument::fromJson(file.readAll()).object();
    return object.value("schema") == "PGN_WALLET_BACKUPS_V1" ? object.value("backups").toArray() : QJsonArray{};
}
inline std::optional<WalletBackupRecord> lastWalletBackup(const QString& journal, const QString& genesis, const QString& wallet)
{
    for (const auto& value : walletBackupRecords(journal)) {
        const auto row = value.toObject();
        if (row.value("genesis") == genesis && row.value("wallet") == wallet) {
            const auto at = QDateTime::fromString(row.value("at").toString(), Qt::ISODate);
            if (at.isValid()) return WalletBackupRecord{at, row.value("file").toString()};
        }
    }
    return std::nullopt;
}
inline bool recordWalletBackup(const QString& journal, const QString& genesis, const QString& wallet, const WalletBackupRecord& record)
{
    QJsonArray kept{QJsonObject{{"genesis", genesis}, {"wallet", wallet},
                                {"at", record.at.toUTC().toString(Qt::ISODate)}, {"file", record.file}}};
    for (const auto& value : walletBackupRecords(journal)) {
        const auto row = value.toObject();
        if (row.value("genesis") != genesis || row.value("wallet") != wallet) kept.append(row);
    }
    QSaveFile file(journal);
    return file.open(QIODevice::WriteOnly) &&
        file.write(QJsonDocument(QJsonObject{{"schema", "PGN_WALLET_BACKUPS_V1"}, {"backups", kept}}).toJson()) > 0 &&
        file.commit();
}
}
