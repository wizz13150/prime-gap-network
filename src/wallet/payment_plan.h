#pragma once
#include "wallet/wallet_refusals.h"
#include "wallet/exact_rpc_money.h"
#include "wallet/payment_journal.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <functional>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>

// A payment before it leaves: what was asked, and what the wallet that pays answers to it. Two wallets, one shape.
//  - PGN Core prepares the transaction (its fee is then exact), signs it, and Horizon reads its number before sending it:
//    an answer that never comes can be looked for by that number, instead of being guessed.
//  - The Mining wallet quotes a fee for one recipient, signs, saves the payment and sends it by itself.
// Nothing here is a window: only questions to `request` and their answers. A question is asked once; nothing is retried
// that could pay twice.
namespace pgn::wallet {
using WalletRequest = std::function<void(const QString& method, const QJsonArray& args, std::function<void(QJsonValue, QString)>)>;

struct PaymentAsk {
    QList<PaymentOutput> outputs;
    int feeFrom = -1;                  // this output pays the fee out of its amount ("Max"); -1: the fee comes on top
    std::optional<qint64> atomsPerKvb; // empty: PGN Core chooses the fee
    QJsonArray coins;                  // chosen by hand; empty: PGN Core chooses
    bool operator==(const PaymentAsk&) const = default;
};
struct PaymentPlan {
    QList<PaymentOutput> outputs; // what each one receives
    qint64 fee{};
    QString psbt;      // PGN Core
    QJsonObject quote; // Mining wallet
    QSet<QString> replaces; // coins ("txid:vout") the signed payment must spend: it takes the place of the one that spends them
    qint64 total() const { qint64 sum = fee; for (const auto& output : outputs) sum += output.amount; return sum; }
};
using PlanReply = std::function<void(std::optional<PaymentPlan>, QString error)>;

// What a failure says of the payment. Whatever is not a certain refusal is Unknown: the payment may have left, its line
// stays in the journal and Horizon looks for it.
enum class Departure { Refused, Left, Saved, Unknown };
// The number of Core's own error, "Core RPC error (-26): …"; 0 for anything else, an answer that could not be read included.
inline int coreErrorCode(const QString& error)
{
    static const QRegularExpression code("^Core RPC error \\((-?\\d+)\\): ");
    return code.match(error).captured(1).toInt();
}
// After "sendrawtransaction". Core checks the whole transaction before it takes it: these numbers are given before that
// point. The general ones (-1, -4, -32603) can be thrown after it, so they prove nothing.
inline Departure coreDeparture(const QString& error)
{
    if (refusal::beforeAsking(error)) return Departure::Refused; // Horizon stopped it: Core was not asked
    switch (coreErrorCode(error)) {
    case -27: return Departure::Left; // already in a block
    case -26: case -25: case -22: // refused by the rules, coins missing or fee too high, not a transaction
    case -28: case -8: case -3: case -32601: case -32600: case -32700: return Departure::Refused; // not even looked at
    default: return Departure::Unknown;
    }
}
// The Mining wallet joins to a failure what it holds: {"pending": true} is a payment signed, saved and without an answer
// from the network. Without that word (its program stopped), nothing is known. Its sentences are for people, not read here,
// but for one: it refuses a new payment while an older one is saved, and that older one is the pending one.
inline Departure miningDeparture(const QJsonValue& answer, const QString& error)
{
    const auto pending = answer.toObject().value("pending");
    if (!pending.isBool()) return Departure::Unknown;
    return pending.toBool() && error != "Retry the saved payment before creating another." ? Departure::Saved : Departure::Refused;
}

// What became of a payment that had no answer, asked to the wallet that made it. Never is said only when the wallet itself
// shows that it has nothing. Unprovable: nobody can tell any more, and the network has long forgotten a payment that no
// block took; the user may stop watching it, but is never told that it did not leave.
enum class Fate { Left, Never, Unknown, Unprovable };
using FateReply = std::function<void(Fate, QString txid, QString why)>;
inline void askCoreFate(const WalletRequest& request, const PaymentJournal& journal, const JournalPayment& payment, int enoughSeconds, FateReply reply)
{
    const auto age = payment.at.secsTo(QDateTime::currentDateTime());
    const auto young = QString("PGN Core doesn't know this payment yet, but it may still be on its way to it. Horizon can tell from %1.").arg(payment.at.addSecs(enoughSeconds + 60).toString("HH:mm"));
    if (!payment.expected.isEmpty())
        return request("gettransaction", {payment.expected}, [=](QJsonValue value, QString error) {
            if (error.isEmpty() && value.toObject().value("txid") == payment.expected) reply(Fate::Left, payment.expected, {});
            else if (coreErrorCode(error) != -5) reply(Fate::Unknown, {}, "PGN Core doesn't answer. Look again in a moment.");
            else if (age < enoughSeconds) reply(Fate::Unknown, {}, young);
            // The wallet doesn't know it; the node itself could still hold it, waiting for a block.
            else request("getmempoolentry", {payment.expected}, [=](QJsonValue, QString error) {
                if (error.isEmpty()) reply(Fate::Left, payment.expected, {});
                else if (coreErrorCode(error) != -5) reply(Fate::Unknown, {}, "PGN Core doesn't answer. Look again in a moment.");
                else reply(Fate::Never, {}, {});
            });
        });
    // Its number was not known: Core's list of payments, read back to before it, is the proof.
    constexpr int page = 100;
    request("listtransactions", {"*", page, 0}, [=, &journal](QJsonValue value, QString error) {
        const auto rows = value.toArray();
        if (!error.isEmpty() || !value.isArray()) return reply(Fate::Unknown, {}, "PGN Core doesn't answer. Look again in a moment.");
        if (age < enoughSeconds) return reply(Fate::Unknown, {}, young);
        qint64 oldest = std::numeric_limits<qint64>::max();
        for (const auto& row : rows) {
            const auto one = row.toObject();
            const auto time = one.value("time").toInteger();
            oldest = std::min(oldest, time);
            const auto known = journal.payment(one.value("txid").toString());
            if (one.value("category") == "send" && (!known || known->guessed) && time >= payment.at.toSecsSinceEpoch() && std::abs(exactAtomicField(one, "amount").value_or(0)) == payment.outputs.first().amount)
                return reply(Fate::Unknown, {}, "A payment of the same amount is in the list below: look at it first.");
        }
        if (rows.size() >= page && oldest > payment.at.toSecsSinceEpoch()) return reply(Fate::Unknown, {}, "Many payments were made since. Look for this one in the list below.");
        reply(Fate::Never, {}, {});
    });
}
// The Mining wallet saves a payment before it sends it, and keeps the last one: "Retry" tells which it is, and sends that
// same one again at most. If it is older than the payment looked for, that one was never saved, so it never left.
inline void askMiningFate(const WalletRequest& request, const PaymentJournal& journal, const JournalPayment& payment, const QList<PaymentJournal::Seen>& history, int enoughSeconds, FateReply reply)
{
    // Its program may still be signing a payment asked a moment ago, and says until then that it keeps none.
    const auto never = [payment, enoughSeconds, reply] {
        if (payment.at.secsTo(QDateTime::currentDateTime()) >= enoughSeconds) return reply(Fate::Never, {}, {});
        reply(Fate::Unknown, {}, QString("The Mining wallet doesn't know this payment yet, but it may still be preparing it. Horizon can tell from %1.").arg(payment.at.addSecs(enoughSeconds + 60).toString("HH:mm")));
    };
    request("retryPayment", {}, [&journal, payment, history, never, reply = std::move(reply)](QJsonValue value, QString error) {
        if (error == "There is no saved payment to retry.") return never();
        if (!error.isEmpty())
            return reply(Fate::Unknown, {}, miningDeparture(value, error) == Departure::Saved ? "The Mining wallet holds a signed payment that the network has not answered yet. Look again in a moment."
                                                                                              : "The Mining wallet doesn't answer. Look again in a moment.");
        const auto txid = value.toString();
        const auto kept = journal.payment(txid);
        // The proof: the last payment it signed is one that it named itself, before this one. A transaction matched by its
        // amount proves nothing: it may be this very payment, given to another of the same amount.
        if (kept && !kept->guessed && kept->id < payment.id) return never();
        for (const auto& seen : history) // made before Horizon kept them; its hour is the one of another computer
            if (!kept && seen.txid == txid && seen.time < payment.at.toSecsSinceEpoch() - PaymentJournal::ClockGap) return never();
        int alike = 0;
        for (const auto& one : journal.unanswered(payment.wallet)) alike += one.total() == payment.total();
        // The nodes forget a payment that no block takes after two weeks.
        reply(payment.at.daysTo(QDateTime::currentDateTime()) > 14 ? Fate::Unprovable : Fate::Unknown, kept ? QString{} : txid,
              kept && !kept->guessed ? "A later payment took its place in the Mining wallet, so nothing proves that it didn't leave. Ask the person you paid before you pay again."
              : kept ? "Horizon could only guess which payment the Mining wallet sent last, so nothing proves that this one didn't leave. Ask the person you paid before you pay again."
              : alike > 1 ? "Several payments of this amount had no answer, and the Mining wallet doesn't tell which one it sent. Ask the people you paid before you pay again."
              : "The Mining wallet has sent a payment that waits for its block. It is probably this one: it will be matched here as soon as a block holds it.");
    });
}
// Core speaks of its fee options in atoms for one byte, with three decimals.
inline QString feeRateText(qint64 atomsPerKvb) { return QString("%1.%2").arg(atomsPerKvb / 1000).arg(atomsPerKvb % 1000, 3, 10, QChar('0')); }

// The fee shown to the user is worked out here, from the coins the prepared payment spends and those it pays, and must be
// the one the node announced: a payment is never reviewed on a number alone.
inline void recountFee(const WalletRequest& request, const PaymentPlan& plan, PlanReply reply)
{
    request("decodepsbt", {plan.psbt}, [plan, reply = std::move(reply)](QJsonValue value, QString error) {
        if (!error.isEmpty()) return reply({}, error);
        const auto prepared = value.toObject();
        const auto transaction = prepared.value("tx").toObject();
        const auto taken = transaction.value("vin").toArray(), coins = prepared.value("inputs").toArray();
        const auto paid = exactTransactionOutput(transaction);
        std::optional<qint64> spent;
        if (!taken.isEmpty() && taken.size() == coins.size()) spent = 0;
        for (qsizetype i = 0; spent && i < coins.size(); ++i) {
            const auto coin = coins[i].toObject();
            // Core gives the coin itself, or the whole transaction it comes from.
            auto amount = exactAtomicField(coin.value("witness_utxo").toObject(), "amount");
            if (!amount) amount = exactAtomicField(coin.value("non_witness_utxo").toObject().value("vout").toArray().at(taken[i].toObject().value("vout").toInt(-1)).toObject(), "value");
            if (amount && *amount >= 0) *spent += *amount; else spent.reset();
        }
        if (!spent || !paid || *spent - *paid != plan.fee) return reply({}, "The fee of this payment could not be verified. Nothing was sent.");
        reply(plan, {});
    });
}
// The passphrase was given for one payment: the wallet locks again as soon as it is signed. A wallet that does not answer
// locks by itself a few seconds later, and the payment goes on.
inline void lockAgain(const WalletRequest& request, std::function<void()> then)
{
    request("walletlock", {}, [then = std::move(then)](QJsonValue, QString) { then(); });
}

inline void planCorePayment(const WalletRequest& request, const PaymentAsk& ask, PlanReply reply)
{
    QJsonArray outputs;
    for (const auto& output : ask.outputs) outputs.append(QJsonObject{{output.address, formatAtomicPgn(output.amount)}});
    QJsonObject options;
    if (ask.feeFrom >= 0) options.insert("subtractFeeFromOutputs", QJsonArray{ask.feeFrom});
    if (ask.atomsPerKvb) options.insert("fee_rate", feeRateText(*ask.atomsPerKvb));
    if (!ask.coins.isEmpty()) options.insert("add_inputs", false);
    request("walletcreatefundedpsbt", {ask.coins, outputs, 0, options, false}, [request, ask, reply = std::move(reply)](QJsonValue value, QString error) {
        if (!error.isEmpty()) return reply({}, error);
        const auto answer = value.toObject();
        const auto fee = exactAtomicField(answer, "fee");
        PaymentPlan plan{ask.outputs, fee.value_or(-1), answer.value("psbt").toString(), {}, {}};
        if (plan.fee < 0 || plan.psbt.isEmpty()) return reply({}, "PGN Core prepared a payment without its fee.");
        if (ask.feeFrom >= 0) {
            auto& pays = plan.outputs[ask.feeFrom].amount;
            pays -= plan.fee;
            if (pays <= 0) return reply({}, "The network fee is larger than what is left.");
        }
        recountFee(request, plan, reply);
    });
}

struct SignedPayment { QString hex, txid; };
// Signs what was reviewed and nothing else: the signed transaction is read back and compared with the plan.
inline void signCorePayment(const WalletRequest& request, const PaymentPlan& plan, std::function<void(SignedPayment, QString error)> reply)
{
    request("walletprocesspsbt", {plan.psbt}, [request, plan, reply = std::move(reply)](QJsonValue value, QString error) {
        const auto hex = value.toObject().value("hex").toString();
        if (!error.isEmpty()) return reply({}, error);
        if (!value.toObject().value("complete").toBool() || hex.isEmpty()) return reply({}, "This wallet doesn't hold every key this payment needs.");
        request("decoderawtransaction", {hex}, [plan, hex, reply](QJsonValue decoded, QString fault) {
            if (!fault.isEmpty()) return reply({}, fault);
            const auto transaction = decoded.toObject();
            // By script: Core writes the same address in its other spelling ("tpgnf…" for "tpgn1q…"), as a real one showed.
            QList<std::pair<QString, qint64>> waited;
            for (const auto& output : plan.outputs)
                waited.append({addressScript(output.address, core::PgnTestnetAddressPolicy()) + addressScript(output.address, core::BasePgnAddressPolicy()), output.amount});
            for (const auto& entry : transaction.value("vout").toArray()) {
                const auto output = entry.toObject();
                if (output.value("scriptPubKey").toObject().value("hex").toString().isEmpty()) continue;
                waited.removeOne(std::pair(output.value("scriptPubKey").toObject().value("hex").toString(), exactAtomicField(output, "value").value_or(-1)));
            }
            // An address nobody can read names no output: it is never taken for one without a script.
            for (const auto& one : waited) if (one.first.isEmpty()) return reply({}, "An address of this payment could not be read. It was not sent.");
            const auto txid = transaction.value("txid").toString();
            auto kept = plan.replaces;
            for (const auto& entry : transaction.value("vin").toArray())
                kept.remove(entry.toObject().value("txid").toString() + ':' + QString::number(entry.toObject().value("vout").toInteger(-1)));
            if (!kept.isEmpty()) return reply({}, "The new version doesn't spend the coins of the first one: both could be paid. It was not sent.");
            // Beside what was asked there is at most the change that comes back.
            if (!waited.isEmpty() || txid.size() != 64 || transaction.value("vout").toArray().size() > plan.outputs.size() + 1) return reply({}, "The signed payment is not the one you reviewed.");
            reply({hex, txid}, {});
        });
    });
}

// The Mining wallet has one recipient and joins at most eight coins; its fee grows with the number of coins.
inline void planMiningPayment(const WalletRequest& request, const PaymentOutput& output, PlanReply reply)
{
    const auto asked = QString::number(output.amount);
    request("quotePayment", {output.address, asked}, [output, asked, reply = std::move(reply)](QJsonValue value, QString error) {
        if (!error.isEmpty()) return reply({}, error);
        const auto quote = value.toObject();
        bool valid = false;
        const auto fee = quote.value("fee_atomic").toString().toLongLong(&valid);
        if (!valid || fee < 0 || quote.value("recipient") != output.address || quote.value("amount_atomic") != asked)
            return reply({}, "The wallet returned an invalid fee quote.");
        reply(PaymentPlan{{output}, fee, {}, quote, {}}, {});
    });
}
inline bool miningCannotCover(const QString& error) { return error.contains("unavailable within the wallet's eight-input limit"); }

// The most the Mining wallet can send at once. Its quotes tell it: the fee of one coin gives the fee of up to eight, and
// each is tried on the whole balance. A balance in more than eight coins has no such answer; the largest amount is then
// found by halves, to a four-thousandth. `going` stops the search when the user has gone on to something else.
inline void planMiningMaximum(const WalletRequest& request, const QString& address, qint64 available, std::function<bool()> going,
                              std::function<void(std::optional<PaymentPlan>, bool partial, QString error)> reply)
{
    struct Search {
        qint64 feeOne{}, low{}, high{};
        int coins = 1, halves = 0;
        std::optional<PaymentPlan> best;
        std::function<void()> next;
    };
    const auto search = std::make_shared<Search>();
    const auto finish = [search, reply](std::optional<PaymentPlan> plan, bool partial, const QString& error) { search->next = {}; reply(plan, partial, error); };
    search->next = [=] {
        if (!going()) { search->next = {}; return; }
        const bool wholes = search->coins <= 8;
        const auto amount = wholes ? available - (search->feeOne * (200 + (search->coins - 1) * 69) + 199) / 200 : std::midpoint(search->low, search->high);
        if (amount <= 0) return finish({}, false, "The balance doesn't cover the network fee.");
        const auto again = search->next; // kept alive during its own answer
        planMiningPayment(request, {address, amount}, [=](std::optional<PaymentPlan> plan, QString error) {
            if (!going()) { search->next = {}; return; }
            if (!plan && !miningCannotCover(error)) return finish({}, false, error);
            if (wholes) {
                if (plan) return finish(plan, false, {});
                if (++search->coins > 8) { search->low = 1; search->high = available; }
                return again();
            }
            (plan ? search->low : search->high) = amount;
            if (plan) search->best = plan;
            if (++search->halves < 12) return again();
            finish(search->best, true, search->best ? QString{} : "The wallet's coins are too small to be joined in one payment.");
        });
    };
    planMiningPayment(request, {address, 1}, [=](std::optional<PaymentPlan> plan, QString error) {
        if (!going()) { search->next = {}; return; }
        if (!plan) return finish({}, false, miningCannotCover(error) ? QString("The balance doesn't cover the network fee.") : error);
        search->feeOne = plan->fee;
        const auto start = search->next;
        start();
    });
}
}
