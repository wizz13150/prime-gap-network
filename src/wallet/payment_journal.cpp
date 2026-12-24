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
sqlite3* PaymentJournal::copy(bool now) const
{
    if (!database_ && !damaged_ && (!tried_.isValid() || tried_.elapsed() > 1000)) const_cast<PaymentJournal*>(this)->reopen(false);
    if (!database_ || (!now && !changed_ && copy_ && stale_ && busy_.isValid() && busy_.elapsed() < 1000)) return copy_;
    const auto version = [this] { // changes when another program has written in the file
        SqlQuery q{SqlBase(database_)};
        return q.exec("PRAGMA data_version") && q.next() ? q.value(0).toLongLong() : qint64(-1);
    }();
    stale_ = version < 0;
    if (stale_) busy_.start();
    if (stale_ || (copy_ && !changed_ && version == version_)) return copy_;
    sqlite3* fresh = nullptr;
    bool good = sqlite3_open(":memory:", &fresh) == SQLITE_OK;
    if (auto* work = good ? sqlite3_backup_init(fresh, "main", database_, "main") : nullptr) {
        good = sqlite3_backup_step(work, -1) == SQLITE_DONE;
        good = sqlite3_backup_finish(work) == SQLITE_OK && good;
    } else good = false;
    if (!good) { sqlite3_close_v2(fresh); stale_ = true; busy_.start(); return copy_; }
    sqlite3_close_v2(copy_);
    copy_ = fresh;
    version_ = version;
    changed_ = false;
    addresses_.reset();
    return copy_;
}
bool PaymentJournal::startWriting()
{
    if (!database_) return false;
    if (!sqlite3_get_autocommit(database_)) sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr); // a writing cut short, for want of memory
    sqlite3_busy_timeout(database_, held_.isValid() && held_.elapsed() < 5000 ? 0 : 250);
    if (sqlite3_exec(database_, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) == SQLITE_OK) return true;
    noteDamage();
    held_.start();
    sqlite3_busy_timeout(database_, 0);
    return false;
}
bool PaymentJournal::endWriting(bool good)
{
    good = good && sqlite3_exec(database_, "COMMIT", nullptr, nullptr, nullptr) == SQLITE_OK;
    if (good) held_.invalidate();
    else {
        noteDamage();
        held_.start();
        sqlite3_exec(database_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    sqlite3_busy_timeout(database_, 0);
    changed_ = true;
    return good;
}
bool PaymentJournal::reopen(bool wait)
{
    if (database_) return true;
    tried_.start();
    sqlite3_close_v2(copy_);
    copy_ = nullptr;
    changed_ = stale_ = true;
    damaged_ = false;
    addresses_.reset();
    notes_.clear();
    if (file_ != ":memory:") QDir().mkpath(QFileInfo(file_).absolutePath());
    if (sqlite3_open_v2(file_.toUtf8().constData(), &database_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) == SQLITE_OK) {
        sqlite3_busy_timeout(database_, wait ? 250 : 0);
        SqlQuery q{SqlBase(database_)};
        bool good = q.exec("PRAGMA synchronous=FULL"); // a payment written here is on the disk before it leaves
        for (const auto* table : {"CREATE TABLE IF NOT EXISTS payment(id INTEGER PRIMARY KEY AUTOINCREMENT,txid TEXT NOT NULL DEFAULT '',wallet TEXT NOT NULL,at INTEGER NOT NULL,fee INTEGER,expected TEXT NOT NULL DEFAULT '',guessed INTEGER NOT NULL DEFAULT 0)",
                                  "CREATE TABLE IF NOT EXISTS output(payment INTEGER NOT NULL,n INTEGER NOT NULL,address TEXT NOT NULL,script TEXT NOT NULL,amount INTEGER NOT NULL,PRIMARY KEY(payment,n))",
                                  "CREATE TABLE IF NOT EXISTS note(txid TEXT PRIMARY KEY,text TEXT NOT NULL)",
                                  "CREATE TABLE IF NOT EXISTS request(id INTEGER PRIMARY KEY AUTOINCREMENT,address TEXT NOT NULL,amount INTEGER,note TEXT NOT NULL,at INTEGER NOT NULL,known TEXT NOT NULL DEFAULT '')",
                                  "CREATE INDEX IF NOT EXISTS payment_txid ON payment(txid)", "CREATE INDEX IF NOT EXISTS payment_wallet ON payment(wallet,id)",
                                  "CREATE INDEX IF NOT EXISTS output_script ON output(script)"})
            good = good && q.exec(QString::fromLatin1(table));
        // A list begun by a test version, before a guess was told from an answer.
        if (good && !q.exec("SELECT guessed FROM payment LIMIT 0")) good = q.exec("ALTER TABLE payment ADD COLUMN guessed INTEGER NOT NULL DEFAULT 1");
        if (good && !q.exec("SELECT known FROM request LIMIT 0")) good = q.exec("ALTER TABLE request ADD COLUMN known TEXT NOT NULL DEFAULT ''");
        if (good && q.exec("SELECT txid,text FROM note")) {
            while (q.next()) notes_.insert(q.value(0).toString(), q.value(1).toString());
            q.finish();
            sqlite3_busy_timeout(database_, 0);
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
PaymentJournal::~PaymentJournal() { sqlite3_close_v2(copy_); sqlite3_close_v2(database_); }

qint64 PaymentJournal::begin(const JournalPayment& payment)
{
    if (payment.outputs.isEmpty() || !startWriting()) return 0;
    SqlQuery q{SqlBase(database_)};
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
    if (good && !payment.note.isEmpty()) good = writeNote(QStringLiteral("payment:%1").arg(id), cleanContactText(payment.note, NoteLength));
    q.finish();
    if (endWriting(good)) return id;
    notes_.remove(QStringLiteral("payment:%1").arg(id));
    return 0;
}
// What became of a payment is known once: refused by a held file, it is written as soon as the file is free.
void PaymentJournal::writeOwed()
{
    for (const auto& one : std::exchange(owed_, {})) if (one.txid.isEmpty()) drop(one.id); else settle(one.id, one.txid);
}
void PaymentJournal::owe(qint64 id, const QString& txid)
{
    owed_.removeIf([id](const Owed& one) { return one.id == id; });
    owed_.append({id, txid});
}
bool PaymentJournal::settle(qint64 id, const QString& txid, bool guessed)
{
    if (!id || txid.isEmpty()) return false;
    if (!startWriting()) { if (!guessed) owe(id, txid); return false; } // a guess is made again from the history
    bool good = true;
    SqlQuery q{SqlBase(database_)};
    if (!guessed) { // the wallet names it: whoever had taken this transaction by likeness has no answer again
        q.prepare("UPDATE payment SET txid='',guessed=0 WHERE txid=? AND guessed=1 AND id<>?");
        q.addBindValue(txid);
        q.addBindValue(qlonglong(id));
        good = q.exec();
    }
    q.prepare("UPDATE payment SET txid=?,guessed=? WHERE id=?");
    q.addBindValue(txid);
    q.addBindValue(guessed ? 1 : 0);
    q.addBindValue(qlonglong(id));
    good = good && q.exec();
    const auto waiting = QStringLiteral("payment:%1").arg(id), text = note(waiting), former = note(txid);
    if (good && !text.isEmpty()) good = writeNote(txid, text) && writeNote(waiting, {});
    q.finish();
    if (endWriting(good)) return true;
    if (!guessed) owe(id, txid);
    if (!text.isEmpty()) {
        notes_.insert(waiting, text);
        if (former.isEmpty()) notes_.remove(txid); else notes_.insert(txid, former);
    }
    return false;
}
bool PaymentJournal::replaced(const QString& former, const QString& txid, std::optional<qint64> fee)
{
    if (former.isEmpty() || txid.isEmpty() || former == txid || !payment(former) || payment(txid) || !startWriting()) return false;
    SqlQuery q{SqlBase(database_)};
    q.prepare("UPDATE payment SET txid=?,fee=COALESCE(?,fee) WHERE txid=?");
    q.addBindValue(txid);
    q.addBindValue(fee ? QVariant(qlonglong(*fee)) : QVariant{});
    q.addBindValue(former);
    bool good = q.exec();
    const auto text = note(former);
    const bool writes = !text.isEmpty() && note(txid).isEmpty();
    if (good && writes) good = writeNote(txid, text);
    q.finish();
    if (endWriting(good)) return true;
    if (writes) notes_.remove(txid);
    return false;
}
void PaymentJournal::drop(qint64 id)
{
    if (!id) return;
    if (!startWriting()) return owe(id, {}); // and a payment whose transaction the wallet named stays, whoever asks
    SqlQuery q{SqlBase(database_)};
    bool good = true;
    for (const auto* text : {"DELETE FROM output WHERE payment=(SELECT id FROM payment WHERE id=? AND (txid='' OR guessed=1))", "DELETE FROM payment WHERE id=? AND (txid='' OR guessed=1)"}) {
        q.prepare(QString::fromLatin1(text));
        q.addBindValue(qlonglong(id));
        good = good && q.exec();
    }
    const auto waiting = QStringLiteral("payment:%1").arg(id), text = note(waiting);
    good = good && writeNote(waiting, {});
    q.finish();
    if (endWriting(good)) return;
    owe(id, {});
    if (!text.isEmpty()) notes_.insert(waiting, text);
}
QList<JournalPayment> PaymentJournal::read(const QString& where, const QVariantList& values, int limit) const
{
    QList<JournalPayment> found;
    auto* const base = copy();
    if (!base) return found;
    SqlQuery q{SqlBase(base)}, outputs{SqlBase(base)};
    q.prepare("SELECT id,txid,wallet,at,fee,expected,guessed FROM payment WHERE " + where + " ORDER BY id DESC LIMIT ?");
    for (const auto& value : values) q.addBindValue(value);
    q.addBindValue(limit);
    outputs.prepare("SELECT address,amount FROM output WHERE payment=? ORDER BY n");
    if (q.exec()) while (q.next()) {
        JournalPayment payment;
        payment.id = q.value(0).toLongLong();
        payment.txid = q.value(1).toString();
        // What became of it is known, though a held file refused it until now.
        const auto owed = std::ranges::find(owed_, payment.id, &Owed::id);
        if (owed != owed_.end() && owed->txid.isEmpty()) continue;
        if (owed != owed_.end()) payment.txid = owed->txid;
        payment.wallet = q.value(2).toString();
        payment.at = QDateTime::fromSecsSinceEpoch(q.value(3).toLongLong());
        if (q.value(4).isValid()) payment.fee = q.value(4).toLongLong();
        payment.expected = q.value(5).toString();
        payment.guessed = q.value(6).toInt() && owed == owed_.end();
        payment.note = note(payment.txid.isEmpty() ? QStringLiteral("payment:%1").arg(payment.id) : payment.txid);
        outputs.bindValue(0, qlonglong(payment.id));
        if (outputs.exec()) while (outputs.next()) payment.outputs.append({outputs.value(0).toString(), outputs.value(1).toLongLong()});
        found.append(payment);
    }
    return found;
}
static QList<JournalPayment> waiting(QList<JournalPayment> found) { found.removeIf([](const JournalPayment& one) { return !one.txid.isEmpty(); }); return found; }
QList<JournalPayment> PaymentJournal::unanswered(const QString& wallet) const { return waiting(read("wallet=? AND txid=''", {wallet}, 100)); }
QList<JournalPayment> PaymentJournal::unansweredTo(const QString& script) const
{
    return script.isEmpty() ? QList<JournalPayment>{} : waiting(read("txid='' AND id IN (SELECT payment FROM output WHERE script=?)", {script}, 100));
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
            if (!settle(waiting[i].id, match.txid, true)) return found; // the file is held: at the next reading
            ++found;
            break;
        }
    }
    return found;
}
QStringList PaymentJournal::addresses() const
{
    auto* const base = copy();
    if (addresses_) return *addresses_;
    QStringList all;
    if (!base) return all;
    SqlQuery q{SqlBase(base)};
    if (q.exec("SELECT DISTINCT address FROM output")) while (q.next()) all.append(q.value(0).toString());
    addresses_ = all;
    return all;
}
QList<JournalPayment> PaymentJournal::payments(const QString& wallet, int limit) const { return read("wallet=?", {wallet}, limit); }
std::optional<JournalPayment> PaymentJournal::payment(const QString& txid) const
{
    const auto owed = std::ranges::find(owed_, txid, &Owed::txid);
    const auto found = txid.isEmpty() ? QList<JournalPayment>{} : owed != owed_.end() ? read("id=?", {qlonglong(owed->id)}, 1) : read("txid=?", {txid}, 1);
    return found.isEmpty() ? std::nullopt : std::optional(found.first());
}
PaidSummary PaymentJournal::paid(const QString& script) const
{
    PaidSummary summary;
    auto* const base = script.isEmpty() ? nullptr : copy();
    if (!base) return summary;
    SqlQuery q{SqlBase(base)};
    q.prepare("SELECT COUNT(DISTINCT payment.id),SUM(output.amount),MAX(payment.at) FROM output JOIN payment ON payment.id=output.payment WHERE output.script=? AND payment.txid<>''");
    q.addBindValue(script);
    if (q.exec() && q.next() && q.value(0).toInt()) summary = {q.value(0).toInt(), q.value(1).toLongLong(), QDateTime::fromSecsSinceEpoch(q.value(2).toLongLong())};
    return summary;
}
qint64 PaymentJournal::keepRequest(const PaymentRequest& request)
{
    if (!startWriting()) return 0;
    SqlQuery q{SqlBase(database_)};
    q.prepare("INSERT INTO request(address,amount,note,at,known) VALUES(?,?,?,?,?)");
    q.addBindValue(request.address);
    q.addBindValue(request.amount ? QVariant(qlonglong(*request.amount)) : QVariant{});
    const auto note = cleanContactText(request.note, NoteLength);
    q.addBindValue(note.isEmpty() ? QString("") : note);
    q.addBindValue(request.at.toSecsSinceEpoch());
    q.addBindValue(request.known.isEmpty() ? QString("") : request.known.join(' '));
    const bool good = q.exec();
    const auto id = qint64(sqlite3_last_insert_rowid(database_));
    q.finish();
    return endWriting(good) ? id : 0;
}
void PaymentJournal::forgetRequest(qint64 id)
{
    if (!startWriting()) return;
    SqlQuery q{SqlBase(database_)};
    q.prepare("DELETE FROM request WHERE id=?");
    q.addBindValue(qlonglong(id));
    const bool good = q.exec();
    q.finish();
    endWriting(good);
}
QList<PaymentRequest> PaymentJournal::requests() const
{
    QList<PaymentRequest> all;
    auto* const base = copy();
    if (!base) return all;
    SqlQuery q{SqlBase(base)};
    if (q.exec("SELECT id,address,amount,note,at,known FROM request ORDER BY id DESC LIMIT 1000")) while (q.next())
        all.append({q.value(0).toLongLong(), q.value(1).toString(), q.value(2).isValid() ? std::optional(q.value(2).toLongLong()) : std::nullopt, q.value(3).toString(), QDateTime::fromSecsSinceEpoch(q.value(4).toLongLong()), q.value(5).toString().split(' ', Qt::SkipEmptyParts)});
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
            const auto asked = request.at.toSecsSinceEpoch();
            if (one.amount <= 0 || one.confirmations < 0 || one.address != mine || one.time < asked - PaymentJournal::ClockGap) continue;
            if ((one.seen && one.seen < asked) || request.known.contains(one.id)) continue; // it was there before: it answers something else
            state.received += std::exchange(one.amount, 0);
            state.last = one.time;
            state.probable = state.probable || !one.seen;
            state.settled = state.settled && one.confirmations > 0;
            if (!request.amount || state.received >= *request.amount) { state.paid = true; break; }
        }
        state.settled = state.settled && state.paid;
    }
    return states;
}
bool PaymentJournal::setNote(const QString& txid, const QString& typed)
{
    if (txid.isEmpty() || !startWriting()) return false;
    const auto former = note(txid);
    if (endWriting(writeNote(txid, cleanContactText(typed, NoteLength)))) return true;
    if (former.isEmpty()) notes_.remove(txid); else notes_.insert(txid, former);
    return false;
}
bool PaymentJournal::writeNote(const QString& txid, const QString& text) // between startWriting and endWriting
{
    SqlQuery q{SqlBase(database_)};
    q.prepare(text.isEmpty() ? "DELETE FROM note WHERE txid=?" : "INSERT OR REPLACE INTO note(txid,text) VALUES(?,?)");
    q.addBindValue(txid);
    if (!text.isEmpty()) q.addBindValue(text);
    if (!q.exec()) return false;
    if (text.isEmpty()) notes_.remove(txid); else notes_.insert(txid, text);
    return true;
}
}
