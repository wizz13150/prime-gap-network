#include "wallet/payment_journal.h"
#include "app/horizon_user_paths.h"
#include "ui/reward_sqlite.h"
#include "wallet/address_book.h"
#include <QFile>
#include <algorithm>
#include <memory>
#include <numeric>
#include <vector>

namespace pgn::wallet {
using ui::rewards::SqlBase;
using ui::rewards::SqlQuery;

PaymentJournal& PaymentJournal::shared(bool testnet)
{
    static const auto open = [](bool testnet) {
        // The folder of the open chain; a test or a study without one falls back on Horizon's own.
        const std::scoped_lock lock(app::mutablePathsMutex);
        const auto root = app::mutablePaths ? app::mutablePaths->dataRoot : app::horizonStateRoot();
        return std::make_unique<PaymentJournal>(QDir(root).filePath(testnet ? "wallet/payments-testnet.sqlite" : "wallet/payments.sqlite"));
    };
    if (testnet) { static const auto journal = open(true); return *journal; }
    static const auto journal = open(false);
    return *journal;
}
PaymentJournal::PaymentJournal(const QString& file) : file_(file) { reopen(); }
void PaymentJournal::noteDamage()
{
    const int code = database_ ? sqlite3_errcode(database_) & 0xff : SQLITE_OK;
    if (code == SQLITE_NOTADB || code == SQLITE_CORRUPT) damaged_ = true;
}
bool PaymentJournal::reopen()
{
    if (database_) return true;
    damaged_ = false;
    addresses_.reset();
    notes_.clear();
    if (file_ != ":memory:") QDir().mkpath(QFileInfo(file_).absolutePath());
    if (sqlite3_open_v2(file_.toUtf8().constData(), &database_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) == SQLITE_OK) {
        sqlite3_busy_timeout(database_, 1000);
        SqlQuery q{SqlBase(database_)};
        bool good = q.exec("PRAGMA synchronous=FULL"); // a payment written here is on the disk before it leaves
        for (const auto* table : {"CREATE TABLE IF NOT EXISTS payment(id INTEGER PRIMARY KEY AUTOINCREMENT,txid TEXT NOT NULL DEFAULT '',wallet TEXT NOT NULL,at INTEGER NOT NULL,fee INTEGER,expected TEXT NOT NULL DEFAULT '',guessed INTEGER NOT NULL DEFAULT 0)",
                                  "CREATE TABLE IF NOT EXISTS output(payment INTEGER NOT NULL,n INTEGER NOT NULL,address TEXT NOT NULL,script TEXT NOT NULL,amount INTEGER NOT NULL,PRIMARY KEY(payment,n))",
                                  "CREATE TABLE IF NOT EXISTS note(txid TEXT PRIMARY KEY,text TEXT NOT NULL)",
                                  "CREATE TABLE IF NOT EXISTS request(id INTEGER PRIMARY KEY AUTOINCREMENT,address TEXT NOT NULL,amount INTEGER,note TEXT NOT NULL,at INTEGER NOT NULL)",
                                  "CREATE INDEX IF NOT EXISTS payment_txid ON payment(txid)", "CREATE INDEX IF NOT EXISTS payment_wallet ON payment(wallet,id)",
                                  "CREATE INDEX IF NOT EXISTS output_script ON output(script)"})
            good = good && q.exec(QString::fromLatin1(table));
        // A list begun by a test version, before a guess was told from an answer.
        if (good && !q.exec("SELECT guessed FROM payment LIMIT 0")) good = q.exec("ALTER TABLE payment ADD COLUMN guessed INTEGER NOT NULL DEFAULT 1");
        if (good && q.exec("SELECT txid,text FROM note")) {
            while (q.next()) notes_.insert(q.value(0).toString(), q.value(1).toString());
            return true;
        }
        noteDamage();
    }
    sqlite3_close_v2(database_); // damaged or not writable: the file is left as it is
    database_ = nullptr;
    return false;
}
QString PaymentJournal::startAgain()
{
    if (!damaged_) return {};
    sqlite3_close_v2(database_);
    database_ = nullptr;
    const auto aside = file_ + QStringLiteral(".unreadable-") + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss");
    if (!QFile::rename(file_, aside)) return {};
    QFile::rename(file_ + "-journal", aside + "-journal"); // what SQLite had begun belongs to the former file
    return reopen() ? aside : QString{};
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
    addresses_.reset();
    if (good && base.commit()) return id;
    noteDamage();
    base.rollback();
    notes_.remove(QStringLiteral("payment:%1").arg(id));
    return 0;
}
void PaymentJournal::settle(qint64 id, const QString& txid, bool guessed)
{
    if (!database_ || !id || txid.isEmpty()) return;
    SqlQuery q{SqlBase(database_)};
    if (!guessed) { // the wallet names it: whoever had taken this transaction by likeness has no answer again
        q.prepare("UPDATE payment SET txid='',guessed=0 WHERE txid=? AND guessed=1 AND id<>?");
        q.addBindValue(txid);
        q.addBindValue(qlonglong(id));
        q.exec();
    }
    q.prepare("UPDATE payment SET txid=?,guessed=? WHERE id=?");
    q.addBindValue(txid);
    q.addBindValue(guessed ? 1 : 0);
    q.addBindValue(qlonglong(id));
    q.exec();
    const auto waiting = QStringLiteral("payment:%1").arg(id), text = note(waiting);
    if (!text.isEmpty() && setNote(txid, text)) setNote(waiting, {});
}
void PaymentJournal::drop(qint64 id)
{
    if (!database_ || !id) return; // and a payment whose transaction the wallet named stays, whoever asks
    addresses_.reset();
    SqlQuery q{SqlBase(database_)};
    for (const auto* text : {"DELETE FROM output WHERE payment=(SELECT id FROM payment WHERE id=? AND (txid='' OR guessed=1))", "DELETE FROM payment WHERE id=? AND (txid='' OR guessed=1)"}) {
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
    q.prepare("SELECT id,txid,wallet,at,fee,expected,guessed FROM payment WHERE " + where + " ORDER BY id DESC LIMIT ?");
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
        payment.guessed = q.value(6).toInt();
        payment.note = note(payment.txid.isEmpty() ? QStringLiteral("payment:%1").arg(payment.id) : payment.txid);
        outputs.bindValue(0, qlonglong(payment.id));
        if (outputs.exec()) while (outputs.next()) payment.outputs.append({outputs.value(0).toString(), outputs.value(1).toLongLong()});
        found.append(payment);
    }
    return found;
}
QList<JournalPayment> PaymentJournal::unanswered(const QString& wallet) const { return read("wallet=? AND txid=''", {wallet}, 100); }
QList<JournalPayment> PaymentJournal::unansweredTo(const QString& script) const
{
    return script.isEmpty() ? QList<JournalPayment>{} : read("txid='' AND id IN (SELECT payment FROM output WHERE script=?)", {script}, 100);
}
int PaymentJournal::reconcile(const QString& wallet, const QList<Seen>& history)
{
    auto waiting = unanswered(wallet);
    if (waiting.isEmpty()) return 0;
    QHash<QString, QList<Seen>> transactions;
    for (const auto& one : history) if (!one.txid.isEmpty()) transactions[one.txid].append(one);
    const auto script = [](const QString& address) { return addressScript(address, core::PgnTestnetAddressPolicy()) + addressScript(address, core::BasePgnAddressPolicy()); };
    // The transactions each payment could be: same addresses, same amounts, not before it. The Mining wallet only knows
    // the hour written in the block, by another computer, which may be early: such a transaction comes last.
    struct Match { QString txid; qint64 rank{}; };
    std::ranges::reverse(waiting); // the oldest first
    QList<QList<Match>> could(waiting.size());
    for (int i = 0; i < waiting.size(); ++i) {
        const auto& lost = waiting[i];
        if (!lost.expected.isEmpty()) continue; // its transaction is known: the wallet is asked for that one
        for (auto it = transactions.cbegin(); it != transactions.cend(); ++it) {
            const auto after = it->first().time - lost.at.toSecsSinceEpoch();
            if (after < -ClockGap) continue;
            const bool same = it->first().address.isEmpty()
                ? it->size() == 1 && (std::abs(it->first().amount) == lost.total() || (lost.fee && std::abs(it->first().amount) == lost.total() + *lost.fee))
                : std::ranges::all_of(lost.outputs, [&](const PaymentOutput& output) {
                      return std::ranges::any_of(*it, [&](const Seen& seen) { return std::abs(seen.amount) == output.amount && script(seen.address) == script(output.address); });
                  });
            if (same && !payment(it.key())) could[i].append({it.key(), after >= 0 ? after : (qint64(1) << 40) - after});
        }
        std::ranges::sort(could[i], {}, &Match::rank);
    }
    // Payments that could be the same transaction are decided together: with fewer transactions than payments, one of them
    // left and another did not, and a wrong choice would have somebody paid twice. They wait, and the user is told.
    int found = 0;
    QSet<QString> taken;
    for (int i = 0; i < waiting.size(); ++i) {
        undecided_.remove(waiting[i].id);
        if (could[i].isEmpty()) continue;
        QSet<int> together{i};
        QSet<QString> choices;
        for (qsizetype before = 0; before != together.size();) {
            before = together.size();
            for (const int one : QSet<int>(together)) for (const auto& match : could[one]) choices.insert(match.txid);
            for (int other = 0; other < waiting.size(); ++other)
                if (std::ranges::any_of(could[other], [&](const Match& match) { return choices.contains(match.txid); })) together.insert(other);
        }
        if (together.size() > choices.size()) { undecided_.insert(waiting[i].id); continue; }
        for (const auto& match : could[i]) {
            if (taken.contains(match.txid)) continue;
            taken.insert(match.txid);
            settle(waiting[i].id, match.txid, true);
            ++found;
            break;
        }
    }
    return found;
}
QStringList PaymentJournal::addresses() const
{
    if (addresses_) return *addresses_;
    QStringList all;
    if (!database_) return all;
    SqlQuery q{SqlBase(database_)};
    if (q.exec("SELECT DISTINCT address FROM output")) while (q.next()) all.append(q.value(0).toString());
    addresses_ = all;
    return all;
}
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
qint64 PaymentJournal::keepRequest(const PaymentRequest& request)
{
    if (!database_) return 0;
    SqlQuery q{SqlBase(database_)};
    q.prepare("INSERT INTO request(address,amount,note,at) VALUES(?,?,?,?)");
    q.addBindValue(request.address);
    q.addBindValue(request.amount ? QVariant(qlonglong(*request.amount)) : QVariant{});
    const auto note = cleanContactText(request.note, NoteLength);
    q.addBindValue(note.isEmpty() ? QString("") : note);
    q.addBindValue(request.at.toSecsSinceEpoch());
    return q.exec() ? qint64(sqlite3_last_insert_rowid(database_)) : 0;
}
void PaymentJournal::forgetRequest(qint64 id)
{
    if (!database_) return;
    SqlQuery q{SqlBase(database_)};
    q.prepare("DELETE FROM request WHERE id=?");
    q.addBindValue(qlonglong(id));
    q.exec();
}
QList<PaymentRequest> PaymentJournal::requests() const
{
    QList<PaymentRequest> all;
    if (!database_) return all;
    SqlQuery q{SqlBase(database_)};
    if (q.exec("SELECT id,address,amount,note,at FROM request ORDER BY id DESC LIMIT 1000")) while (q.next())
        all.append({q.value(0).toLongLong(), q.value(1).toString(), q.value(2).isValid() ? std::optional(q.value(2).toLongLong()) : std::nullopt, q.value(3).toString(), QDateTime::fromSecsSinceEpoch(q.value(4).toLongLong())});
    return all;
}
QList<RequestState> requestStates(const QList<PaymentRequest>& requests, QList<Receipt> receipts)
{
    const auto script = [](const QString& address) { return addressScript(address, core::PgnTestnetAddressPolicy()) + addressScript(address, core::BasePgnAddressPolicy()); };
    for (auto& one : receipts) one.address = script(one.address);
    std::ranges::stable_sort(receipts, {}, &Receipt::time);
    QList<RequestState> states(requests.size());
    std::vector<qsizetype> order(size_t(requests.size()));
    std::iota(order.begin(), order.end(), 0);
    std::ranges::stable_sort(order, {}, [&](qsizetype i) { return requests[i].at; });
    for (const auto i : order) {
        const auto& request = requests[i];
        auto& state = states[i];
        const auto mine = script(request.address);
        state.settled = true;
        for (auto& one : receipts) {
            if (one.amount <= 0 || one.address != mine || one.time < request.at.toSecsSinceEpoch() - 7200) continue; // the hour of a block may be two hours early
            state.received += std::exchange(one.amount, 0);
            state.last = one.time;
            state.settled = state.settled && one.confirmations > 0;
            if (!request.amount || state.received >= *request.amount) { state.paid = true; break; }
        }
        state.settled = state.settled && state.paid;
    }
    return states;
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
