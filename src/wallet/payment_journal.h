#pragma once
#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <optional>
struct sqlite3;

// What the user knows of their payments and the chain does not: whom they paid and why. The Mining wallet's history gives
// no recipient, and no wallet keeps a note. Horizon writes a payment here before it leaves, so an answer that is lost, or
// a computer that stops at that moment, never makes a payment disappear or leave twice. No key and nothing secret is
// kept; the file stays on this computer, one for each chain.
namespace pgn::wallet {
struct PaymentOutput {
    QString address;
    qint64 amount{};
    bool operator==(const PaymentOutput&) const = default;
};
struct JournalPayment {
    qint64 id{};
    QString txid;   // empty: no answer yet, the payment may have left
    QString wallet; // "mining", or "core:" and the name of the PGN Core wallet
    QDateTime at;
    std::optional<qint64> fee;
    QString note;
    QList<PaymentOutput> outputs;
    QString expected; // the transaction it will be if it leaves, when the wallet signed it before sending: enough to find it again
    bool guessed{};   // its transaction was found by likeness, not told by the wallet: good to show, never a proof
    qint64 total() const { qint64 sum = 0; for (const auto& output : outputs) sum += output.amount; return sum; }
};
// Coins asked to somebody, and what arrived on the address since.
struct PaymentRequest {
    qint64 id{};
    QString address;
    std::optional<qint64> amount; // empty: whatever they give
    QString note;
    QDateTime at;
    QStringList known; // the coins that were already there when it was made (Receipt::id): they never pay it
};
// seen: when this computer first knew of it, 0 when the wallet does not tell it; its time may be the one of a block, up
// to two hours early.
struct Receipt { QString address; qint64 amount{}, time{}; int confirmations{}; QString id; qint64 seen{}; };
struct RequestState {
    qint64 received{};
    qint64 last{};   // when the latest coins of it arrived
    bool paid{};     // the whole amount is there
    bool settled{};  // and every coin of it is in a block
    bool probable{}; // the wallet does not tell when it first saw these coins: they may have been sent before the request
};
// Coins count once: with several requests on one address, the oldest is paid first.
QList<RequestState> requestStates(const QList<PaymentRequest>& requests, QList<Receipt> receipts);
struct PaidSummary {
    int times{};
    qint64 total{};
    QDateTime last;
};

class PaymentJournal final {
public:
    static constexpr int NoteLength = 300;
    // The journal of this chain, in the folder of its data.
    static PaymentJournal& shared(bool testnet);
    explicit PaymentJournal(const QString& file); // ":memory:" keeps nothing after the run
    ~PaymentJournal();
    PaymentJournal(const PaymentJournal&) = delete;
    // Nothing is sent without its line here: a payment without a trace could be paid twice. Not ready, it tries again at
    // each call of reopen(), so a file that was held for a moment stops nobody for long.
    bool ready() const { return database_; }
    QString file() const { return file_; }
    bool reopen(bool wait = true);
    // Can it be read now? Another program may hold the file: the pages then go on with what was read last.
    bool readable() const { return copy(true) && !stale_; }
    bool damaged() const { return damaged_; } // read, and not a list of payments
    // The damaged file is kept under another name, told in the answer, and a new list starts. Only when the user asks.
    QString startAgain();

    // Before the payment leaves. The number names it until its transaction is known; 0: it could not be written, and the
    // payment must not leave.
    qint64 begin(const JournalPayment& payment);
    // It left. `guessed`: the transaction was matched by its amount and its hour; the wallet did not name it.
    bool settle(qint64 id, const QString& txid, bool guessed = false);
    // The same payment with a higher fee took the place of its first version (or the first one arrived after all): its line,
    // its fee and its note follow. False: this payment is not in the list, or the file is held; the history says it again.
    bool replaced(const QString& former, const QString& txid, std::optional<qint64> fee);
    void drop(qint64 id);                        // the wallet refused it: nothing left
    void writeOwed();                            // those of the two above that a held file refused; at each reading of the wallet
    QList<JournalPayment> unanswered(const QString& wallet) const;
    QList<JournalPayment> unansweredTo(const QString& script) const; // from any wallet: they may have left
    // What the wallet's own history says of its payments. A payment that had no answer and is found there left: it takes
    // its transaction. When several payments could be the same transaction, none takes it: nobody can tell which one left.
    // Answers how many were found.
    struct Seen { QString txid, address; qint64 amount{}, time{}; }; // address: empty when the wallet does not tell it
    int reconcile(const QString& wallet, const QList<Seen>& history);
    bool undecided(qint64 id) const { return undecided_.contains(id); } // one of several that could be the transaction found
    static constexpr qint64 ClockGap = 2 * 3600; // the hour of a block is the one of another computer, up to two hours early
    QStringList addresses() const; // every address paid, or that a payment was meant for

    QList<JournalPayment> payments(const QString& wallet, int limit) const; // the latest first
    std::optional<JournalPayment> payment(const QString& txid) const;
    // By script, so every spelling of an address counts as the same person.
    PaidSummary paid(const QString& script) const;

    qint64 keepRequest(const PaymentRequest& request); // 0: it could not be written
    void forgetRequest(qint64 id);
    QList<PaymentRequest> requests() const; // the latest first

    // A note on any transaction, received or sent.
    QString note(const QString& txid) const { return notes_.value(txid); }
    const QHash<QString, QString>& notes() const { return notes_; }
    bool setNote(const QString& txid, const QString& text);

private:
    QList<JournalPayment> read(const QString& where, const QVariantList& values, int limit) const;
    void noteDamage();
    // The window never waits for a reading: it reads a copy in memory, taken again when the file has changed. A writing
    // waits once, about half a second, and the next ones not at all while the file is still held.
    sqlite3* copy(bool now = false) const;
    bool startWriting();
    bool endWriting(bool good);
    bool writeNote(const QString& txid, const QString& text);
    mutable sqlite3* copy_{};
    mutable bool stale_{true}, changed_{true}; // stale: the file is held; changed: by a writing of ours
    mutable qint64 version_{-1};
    mutable QElapsedTimer tried_, busy_; // finding the file held already costs some 20 ms: once a second is enough
    QElapsedTimer held_;
    struct Owed { qint64 id{}; QString txid; }; // no transaction: it never left
    QList<Owed> owed_;
    void owe(qint64 id, const QString& txid);
    const QString file_;
    sqlite3* database_{};
    bool damaged_{};
    mutable std::optional<QStringList> addresses_; // asked at each key: read once, until a payment comes or goes
    QHash<QString, QString> notes_;
    QSet<qint64> undecided_;
};
}
