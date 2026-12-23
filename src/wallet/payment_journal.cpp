#include "wallet/payment_journal.h"
#include "app/horizon_user_paths.h"
#include "ui/reward_sqlite.h"
#include "wallet/address_book.h"
#include <QFile>
#include <memory>

namespace pgn::wallet {
using ui::rewards::SqlBase;
using ui::rewards::SqlQuery;

PaymentJournal& PaymentJournal::shared(bool testnet)
{
    static const auto journal = [testnet] {
        // The folder of the open chain; a test or a study without one falls back on Horizon's own.
        const std::scoped_lock lock(app::mutablePathsMutex);
        const auto root = app::mutablePaths ? app::mutablePaths->dataRoot : app::horizonStateRoot();
        return std::make_unique<PaymentJournal>(QDir(root).filePath(testnet ? "wallet/payments-testnet.sqlite" : "wallet/payments.sqlite"));
    }();
    return *journal;
}
PaymentJournal::PaymentJournal(const QString& file)
{
    if (file != ":memory:") QDir().mkpath(QFileInfo(file).absolutePath());
    if (sqlite3_open_v2(file.toUtf8().constData(), &database_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) == SQLITE_OK) {
        sqlite3_busy_timeout(database_, 1000);
        SqlQuery q{SqlBase(database_)};
        bool good = q.exec("PRAGMA synchronous=FULL"); // a payment written here is on the disk before it leaves
        for (const auto* table : {"CREATE TABLE IF NOT EXISTS payment(id INTEGER PRIMARY KEY AUTOINCREMENT,txid TEXT NOT NULL DEFAULT '',wallet TEXT NOT NULL,at INTEGER NOT NULL,fee INTEGER,expected TEXT NOT NULL DEFAULT '')",
                                  "CREATE TABLE IF NOT EXISTS output(payment INTEGER NOT NULL,n INTEGER NOT NULL,address TEXT NOT NULL,script TEXT NOT NULL,amount INTEGER NOT NULL,PRIMARY KEY(payment,n))",
                                  "CREATE TABLE IF NOT EXISTS note(txid TEXT PRIMARY KEY,text TEXT NOT NULL)",
                                  "CREATE INDEX IF NOT EXISTS payment_txid ON payment(txid)", "CREATE INDEX IF NOT EXISTS payment_wallet ON payment(wallet,id)",
                                  "CREATE INDEX IF NOT EXISTS output_script ON output(script)"})
            good = good && q.exec(QString::fromLatin1(table));
        if (good && q.exec("SELECT txid,text FROM note")) {
            while (q.next()) notes_.insert(q.value(0).toString(), q.value(1).toString());
            return;
        }
    }
    sqlite3_close_v2(database_); // damaged or not writable: the file is left as it is
    database_ = nullptr;
}
PaymentJournal::~PaymentJournal() { sqlite3_close_v2(database_); }

qint64 PaymentJournal::begin(const JournalPayment& payment)
{
    if (!database_ || payment.outputs.isEmpty()) return 0;
    SqlBase base(database_);
    if (!base.transaction()) return 0;
    SqlQuery q(base);
    q.prepare("INSERT INTO payment(wallet,at,fee,expected) VALUES(?,?,?,?)");
    q.addBindValue(payment.wallet);
    q.addBindValue(payment.at.toSecsSinceEpoch());
    q.addBindValue(payment.fee ? QVariant(qlonglong(*payment.fee)) : QVariant{});
    q.addBindValue(payment.expected.isNull() ? QString("") : payment.expected);
    bool good = q.exec();
    const auto id = good ? qint64(sqlite3_last_insert_rowid(database_)) : 0;
    q.prepare("INSERT INTO output(payment,n,address,script,amount) VALUES(?,?,?,?,?)");
    for (int n = 0; good && n < payment.outputs.size(); ++n) {
        const auto& output = payment.outputs[n];
        const QVariant values[]{qlonglong(id), n, output.address, addressScript(output.address, core::PgnTestnetAddressPolicy()) + addressScript(output.address, core::BasePgnAddressPolicy()), qlonglong(output.amount)};
        for (int i = 0; i < 5; ++i) q.bindValue(i, values[i]);
        good = q.exec();
    }
    // Until its transaction is known, its note waits under its own number.
    if (good && !payment.note.isEmpty()) good = setNote(QStringLiteral("payment:%1").arg(id), payment.note);
    q.finish();
    if (good && base.commit()) return id;
    base.rollback();
    return 0;
}
void PaymentJournal::settle(qint64 id, const QString& txid)
{
    if (!database_ || !id || txid.isEmpty()) return;
    SqlQuery q{SqlBase(database_)};
    q.prepare("UPDATE payment SET txid=? WHERE id=?");
    q.addBindValue(txid);
    q.addBindValue(qlonglong(id));
    q.exec();
    const auto waiting = QStringLiteral("payment:%1").arg(id), text = note(waiting);
    if (!text.isEmpty() && setNote(txid, text)) setNote(waiting, {});
}
void PaymentJournal::drop(qint64 id)
{
    if (!database_ || !id) return;
    SqlQuery q{SqlBase(database_)};
    for (const auto* text : {"DELETE FROM output WHERE payment=?", "DELETE FROM payment WHERE id=?"}) {
        q.prepare(QString::fromLatin1(text));
        q.addBindValue(qlonglong(id));
        q.exec();
    }
    setNote(QStringLiteral("payment:%1").arg(id), {});
}
QList<JournalPayment> PaymentJournal::read(const QString& where, const QVariantList& values, int limit) const
{
    QList<JournalPayment> found;
    if (!database_) return found;
    SqlQuery q{SqlBase(database_)}, outputs{SqlBase(database_)};
    q.prepare("SELECT id,txid,wallet,at,fee,expected FROM payment WHERE " + where + " ORDER BY id DESC LIMIT ?");
    for (const auto& value : values) q.addBindValue(value);
    q.addBindValue(limit);
    outputs.prepare("SELECT address,amount FROM output WHERE payment=? ORDER BY n");
    if (q.exec()) while (q.next()) {
        JournalPayment payment;
        payment.id = q.value(0).toLongLong();
        payment.txid = q.value(1).toString();
        payment.wallet = q.value(2).toString();
        payment.at = QDateTime::fromSecsSinceEpoch(q.value(3).toLongLong());
        if (q.value(4).isValid()) payment.fee = q.value(4).toLongLong();
        payment.expected = q.value(5).toString();
        payment.note = note(payment.txid.isEmpty() ? QStringLiteral("payment:%1").arg(payment.id) : payment.txid);
        outputs.bindValue(0, qlonglong(payment.id));
        if (outputs.exec()) while (outputs.next()) payment.outputs.append({outputs.value(0).toString(), outputs.value(1).toLongLong()});
        found.append(payment);
    }
    return found;
}
QList<JournalPayment> PaymentJournal::unanswered(const QString& wallet) const { return read("wallet=? AND txid=''", {wallet}, 100); }
QList<JournalPayment> PaymentJournal::payments(const QString& wallet, int limit) const { return read("wallet=?", {wallet}, limit); }
std::optional<JournalPayment> PaymentJournal::payment(const QString& txid) const
{
    const auto found = txid.isEmpty() ? QList<JournalPayment>{} : read("txid=?", {txid}, 1);
    return found.isEmpty() ? std::nullopt : std::optional(found.first());
}
PaidSummary PaymentJournal::paid(const QString& script) const
{
    PaidSummary summary;
    if (!database_ || script.isEmpty()) return summary;
    SqlQuery q{SqlBase(database_)};
    q.prepare("SELECT COUNT(DISTINCT payment.id),SUM(output.amount),MAX(payment.at) FROM output JOIN payment ON payment.id=output.payment WHERE output.script=? AND payment.txid<>''");
    q.addBindValue(script);
    if (q.exec() && q.next() && q.value(0).toInt()) summary = {q.value(0).toInt(), q.value(1).toLongLong(), QDateTime::fromSecsSinceEpoch(q.value(2).toLongLong())};
    return summary;
}
bool PaymentJournal::setNote(const QString& txid, const QString& typed)
{
    if (!database_ || txid.isEmpty()) return false;
    const auto text = cleanContactText(typed, NoteLength);
    SqlQuery q{SqlBase(database_)};
    q.prepare(text.isEmpty() ? "DELETE FROM note WHERE txid=?" : "INSERT OR REPLACE INTO note(txid,text) VALUES(?,?)");
    q.addBindValue(txid);
    if (!text.isEmpty()) q.addBindValue(text);
    if (!q.exec()) return false;
    if (text.isEmpty()) notes_.remove(txid); else notes_.insert(txid, text);
    return true;
}
}
