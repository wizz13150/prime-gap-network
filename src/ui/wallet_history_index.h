#pragma once
#include "ui/wallet_history_tools.h"
#include "wallet/address_book.h"
#include "wallet/address_check.h"
#include "wallet/payment_journal.h"
#include <QCoreApplication>
#include <QThread>
#include <QThreadPool>
#include <memory>

// A history of a hundred thousand entries, read, sorted and searched away from the window. Three steps, each made once and
// never changed afterwards, so any thread may look at them: what Core said (WalletHistoryRead), the lines it makes with
// the names and the notes of the user (WalletHistoryList), and those that answer what is asked (WalletHistoryFound). The
// window keeps the last one and draws one page of it.
namespace pgn::ui {
// Forgetting a hundred thousand entries takes as long as making them: that is not done by the window either.
template <class T> std::shared_ptr<const T> freedElsewhere(T&& made)
{
    return {new T(std::move(made)), [](const T* old) {
        const auto* app = QCoreApplication::instance();
        if (app && !QCoreApplication::closingDown() && QThread::currentThread() == app->thread()) QThreadPool::globalInstance()->start([old] { delete old; });
        else delete old;
    }};
}
struct WalletHistoryRead {
    std::vector<QJsonObject> entries;
    QSet<QString> known; // the identities of these entries
    bool same{};         // nothing changed since the reading before
    // What the other pages ask of it, looked for once.
    std::vector<QJsonObject> flow;       // the coins on their way, and the two blocks that give the pace of the chain
    std::vector<QJsonObject> recent;     // what may still change the balance
    QStringList waiting;                 // payments out of any block
    QHash<QString, qint64> sent;         // the confirmations of each payment
    QList<wallet::PaymentJournal::Seen> payments;
    QList<wallet::Receipt> receipts;
    QStringList payees, nameless;        // addresses paid; payments whose address Core does not tell
    struct Follow { QString former, faster; std::optional<qint64> fee; };
    QList<Follow> follows;               // payments that another version of them replaced
};
// The version of a payment that lives, for each one that was replaced: Core names the payments that share their coins; the
// same people and the same sums make it the same payment.
inline QList<WalletHistoryRead::Follow> walletFollows(std::vector<QJsonObject>& entries, bool testnet)
{
    QList<WalletHistoryRead::Follow> follows;
    QStringList fallen;
    for (const auto& entry : entries) if (entry.value("category") == "send" && walletEntryVoid(entry) && !walletEntryRivals(entry).isEmpty()) fallen.append(entry.value("txid").toString());
    if (fallen.isEmpty()) return follows;
    fallen.removeDuplicates();
    QHash<QString, QList<QJsonObject*>> sends;
    for (auto& entry : entries) if (entry.value("category") == "send") sends[entry.value("txid").toString()].append(&entry);
    const auto people = [&](const QString& txid) {
        QStringList all;
        for (const auto* one : sends.value(txid)) all.append(wallet::checkAddress(one->value("address").toString(), testnet).script + ':' + QString::number(wallet::exactAtomicField(*one, "amount").value_or(0)));
        all.sort();
        return all;
    };
    for (const auto& txid : fallen) for (const auto& rival : walletEntryRivals(*sends.value(txid).first())) {
        if (!sends.contains(rival) || walletEntryVoid(*sends.value(rival).first()) || people(rival) != people(txid)) continue;
        for (auto* entry : sends.value(txid)) entry->insert("faster", rival);
        const auto fee = wallet::exactAtomicField(*sends.value(rival).first(), "fee");
        follows.append({txid, rival, fee ? std::optional(std::abs(*fee)) : std::nullopt});
        break;
    }
    return follows;
}
// Pages of Core's list after the entries read before (`base`); or, with `former`, the latest pages joined to a history
// already read whole. Nothing: they can't be joined, and older pages must be read.
inline std::shared_ptr<const WalletHistoryRead> readWalletHistory(const std::shared_ptr<const WalletHistoryRead>& base, const QList<QJsonArray>& pages, bool join, const std::shared_ptr<const WalletHistoryRead>& former, bool testnet)
{
    WalletHistoryRead read;
    if (base) { read.entries = base->entries; read.known = base->known; }
    for (qsizetype i = 0; i < pages.size(); ++i) for (const auto& entry : pages[i]) {
        const auto row = entry.toObject();
        const auto identity = walletHistoryIdentity(row);
        // A payment that arrives between two pages moves the older ones down: a repeated entry is kept once.
        if ((base || i) && read.known.contains(identity)) continue;
        read.known.insert(identity);
        read.entries.push_back(row);
    }
    if (join) {
        auto joined = joinWalletHistory(read.entries, former->entries);
        if (!joined) return {};
        read.entries = std::move(joined->entries);
        read.known = std::move(joined->known);
    }
    read.follows = walletFollows(read.entries, testnet);
    read.same = former && read.entries == former->entries;
    QSet<QString> payees;
    const QJsonObject* pace = nullptr; // nothing older is on its way; a thousand blocks are enough to measure the time between two
    for (const auto& entry : read.entries) {
        const auto confirmations = entry.value("confirmations").toInteger();
        const auto category = entry.value("category").toString(), txid = entry.value("txid").toString(), address = entry.value("address").toString();
        if (confirmations <= 2 * walletRewardConfirmations()) read.recent.push_back(entry);
        // Of a payment that was replaced, only the version that lives is on its way.
        if (confirmations <= walletRewardConfirmations() && !walletEntryReplaced(entry)) read.flow.push_back(entry);
        else if (confirmations <= 1000 && !walletEntryReplaced(entry) && (!pace || confirmations > pace->value("confirmations").toInteger())) pace = &entry;
        if (category == "send") {
            const bool lives = !walletEntryVoid(entry);
            if (lives && !confirmations && !read.waiting.contains(txid)) read.waiting.append(txid);
            read.sent.insert(txid, confirmations);
            read.payments.append({txid, address, wallet::exactAtomicField(entry, "amount").value_or(0), walletHistoryTime(entry)});
            if (address.isEmpty()) read.nameless.append(txid);
            else if (!payees.contains(address)) { payees.insert(address); read.payees.append(address); }
        } else if (category == "receive" && !walletEntryVoid(entry))
            read.receipts.append({address, wallet::exactAtomicField(entry, "amount").value_or(0), walletHistoryTime(entry), entry.value("confirmations").toInt(),
                                  txid + ':' + QString::number(entry.value("vout").toInteger()), entry.value("timereceived").toInteger()});
    }
    if (pace) read.flow.push_back(*pace);
    return freedElsewhere(std::move(read));
}
struct WalletHistoryList {
    std::shared_ptr<const WalletHistoryRead> read;
    std::vector<WalletHistoryRow> rows; // newest first
    WalletDayDelegate::Counts counting{}; // those that wait for confirmations
};
// What is asked of the whole list. column: -1, by date.
struct WalletHistoryQuery {
    int kind{};
    QString text, script;
    QDate since, until;
    int column{};
    bool ascending{};
    bool byDate() const { return column == 0; }
    bool plain() const { return !kind && text.isEmpty() && !since.isValid(); }
    bool operator==(const WalletHistoryQuery&) const = default;
};
struct WalletHistoryFound {
    std::shared_ptr<const WalletHistoryList> list;
    WalletHistoryQuery query;
    std::vector<const WalletHistoryRow*> rows;
    struct Day { qint64 sum{}; int entries{}; };
    QHash<QDate, Day> days; // what the entries found for a day add up to, on whichever page they are
    QString sought;         // an entry, or a transaction, and its place among those found
    int at{-1};
};
// The names and the notes are taken when the work is asked: another thread never touches the contacts or the journal.
struct WalletHistoryWords {
    QList<wallet::Contact> contacts;
    QHash<QString, QString> notes;
    QHash<QString, std::pair<QString, bool>> payees; // of the payments whose address Core does not tell; and whether it is a guess
    bool testnet{};
};
inline std::shared_ptr<const WalletHistoryList> listWalletHistory(const std::shared_ptr<const WalletHistoryRead>& read, const WalletHistoryWords& words)
{
    const auto script = [&](const QString& address) { return wallet::checkAddress(address, words.testnet).script; };
    QHash<QString, QString> names;
    for (const auto& contact : words.contacts) names.insert(script(contact.address), contact.name);
    auto entries = read->entries;
    for (auto& entry : entries) {
        const auto txid = entry.value("txid").toString();
        if (!words.payees.isEmpty() && entry.value("category") == "send" && entry.value("address").toString().isEmpty())
            if (const auto payee = words.payees.constFind(txid); payee != words.payees.cend()) {
                entry.insert("address", payee->first);
                if (payee->second) entry.insert("payee_probable", true);
            }
        if (const auto note = words.notes.value(txid); !note.isEmpty()) entry.insert("note", note);
    }
    WalletHistoryList list{read, walletHistoryRows(entries, [&](const QString& address) { const auto key = script(address); return key.isEmpty() ? QString{} : names.value(key); }, script)};
    list.counting = WalletDayDelegate::counting(list.rows);
    return freedElsewhere(std::move(list));
}
inline std::shared_ptr<const WalletHistoryFound> findWalletHistory(const std::shared_ptr<const WalletHistoryList>& list, const WalletHistoryQuery& query, const QString& sought)
{
    WalletHistoryFound found{list, query, {}, {}, sought, -1};
    QSet<QString> charged; // a fee is counted once in the whole list
    for (const auto& row : list->rows) {
        if (query.kind && int(row.kind) != query.kind) continue;
        if (query.since.isValid() && (row.day < query.since || row.day > query.until)) continue;
        // An address has two spellings, and Core's list may hold the other one.
        if (!query.text.isEmpty() && !row.search.contains(query.text) && (query.script.isEmpty() || row.script != query.script)) continue;
        found.rows.push_back(&row);
        // Coins that are not in the balance yet, or never will be, are left out of the sum.
        if (!query.byDate() || walletEntryVoid(row.entry) || row.entry.value("category") == "immature") continue;
        auto& day = found.days[row.day];
        day.sum += wallet::exactAtomicField(row.entry, "amount").value_or(0) + walletFeeOnce(row.entry, charged);
        ++day.entries;
    }
    if (query.byDate()) {
        if (query.ascending) std::reverse(found.rows.begin(), found.rows.end());
    } else {
        // Each key is read once; entries that are equal stay in the order of their dates, the newest first.
        const auto sort = [&](auto keyOf) {
            std::vector<std::pair<decltype(keyOf(*found.rows.front())), const WalletHistoryRow*>> keys;
            keys.reserve(found.rows.size());
            for (const auto* row : found.rows) keys.emplace_back(keyOf(*row), row);
            std::stable_sort(keys.begin(), keys.end(), [&](const auto& a, const auto& b) { return query.ascending ? a.first < b.first : b.first < a.first; });
            for (size_t i = 0; i < keys.size(); ++i) found.rows[i] = keys[i].second;
        };
        if (query.column == 3) sort([](const WalletHistoryRow& row) { return wallet::exactAtomicField(row.entry, "amount").value_or(0); });
        else if (query.column == 4) sort([](const WalletHistoryRow& row) { return walletEntryVoid(row.entry) ? qint64(-1) : row.entry.value("confirmations").toInteger(); });
        else sort([column = query.column](const WalletHistoryRow& row) { return walletHistoryCells(row).value(column).toLower(); });
    }
    if (!sought.isEmpty()) {
        const auto place = std::ranges::find_if(found.rows, [&](const WalletHistoryRow* row) { return row->identity == sought || row->entry.value("txid") == sought; });
        if (place != found.rows.end()) found.at = int(place - found.rows.begin());
    }
    return freedElsewhere(std::move(found));
}
}
