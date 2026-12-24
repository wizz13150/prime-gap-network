#pragma once
#include "wallet/address_check.h"
#include "wallet/currency_units.h"
#include "wallet/payment_plan.h"
#include <cmath>

// A payment that waits for its block at a fee that is too low: the same payment again, with a higher fee, in the place of
// the first. The new version spends every coin of the former one, so the network can keep only one of the two: whatever
// is lost on the way, nobody is ever paid twice. The people paid receive the same amounts; the fee comes out of the change
// or of other coins of the wallet, never out of what they receive.
// Same rule as payment_plan.h: only questions to `request`, and nothing here is a window.
namespace pgn::wallet {
struct WaitingPayment {
    QString txid;
    QList<PaymentOutput> outputs; // without the change
    qint64 fee{}, vsize{};
    QJsonArray inputs;            // the coins it spends, all of them kept
    QString change;               // the address its change comes back to; empty: it has none
    qint64 rate{};                // what it pays now, in atoms for 1,000 bytes
    qint64 lowest{};              // the least that nodes accept to put another version in its place
    qint64 total() const { qint64 sum = fee; for (const auto& output : outputs) sum += output.amount; return sum; }
};
namespace speedup {
inline constexpr char InBlock[] = "This payment is already in a block. It needs no higher fee.";
inline constexpr char Gone[] = "This payment was given up, or another one took its place. There is nothing to speed up.";
inline constexpr char NotHeld[] = "This node doesn't hold this payment just now, so its fee can't be raised here. PGN Core offers it again by itself.";
inline constexpr char Followed[] = "Another payment already spends the change of this one. Speed up that one instead: it brings this one along.";
inline constexpr char Unusual[] = "This payment was made in a way that Horizon can't repeat exactly. Its fee stays as it is.";
inline constexpr char Silent[] = "PGN Core doesn't answer. Try again in a moment.";
inline constexpr char NothingLeft[] = "Nothing else in this wallet can pay a higher fee, and Horizon never takes it out of what you send.";
inline qint64 atomsPerKvb(double coins) { return qint64(std::ceil(coins * double(AtomicUnitsPerCoin) - 1e-3)); }
}
// May it still be replaced? Asked before the fee is proposed, and once more before the new version is signed.
inline QString whyNotFaster(const QJsonObject& transaction)
{
    const auto confirmations = transaction.value("confirmations").toInteger(-1);
    if (confirmations > 0) return QString(speedup::InBlock);
    const auto details = transaction.value("details").toArray();
    const bool abandoned = std::ranges::any_of(details, [](const QJsonValue& one) { return one.toObject().value("abandoned").toBool(); });
    if (confirmations < 0 || abandoned || !transaction.value("mempoolconflicts").toArray().isEmpty() || !transaction.value("replaced_by_txid").toString().isEmpty()) return QString(speedup::Gone);
    return {};
}
inline void readWaitingPayment(const WalletRequest& request, const QString& txid, std::function<void(std::optional<WaitingPayment>, QString why)> reply)
{
    request("gettransaction", {txid, true}, [request, txid, reply = std::move(reply)](QJsonValue value, QString error) {
        const auto answer = value.toObject();
        if (!error.isEmpty() || answer.value("txid") != txid) return reply({}, coreErrorCode(error) == -5 ? QString(speedup::Gone) : QString(speedup::Silent));
        if (const auto why = whyNotFaster(answer); !why.isEmpty()) return reply({}, why);
        WaitingPayment payment;
        payment.txid = txid;
        const auto fee = exactAtomicField(answer, "fee");
        const auto decoded = answer.value("decoded").toObject();
        payment.vsize = decoded.value("vsize").toInteger();
        for (const auto& input : decoded.value("vin").toArray()) {
            const auto coin = input.toObject();
            payment.inputs.append(QJsonObject{{"txid", coin.value("txid")}, {"vout", coin.value("vout")}});
        }
        QSet<QString> scripts;
        bool usual = fee && *fee <= 0 && payment.vsize > 0 && !payment.inputs.isEmpty();
        for (const auto& output : decoded.value("vout").toArray()) {
            const auto one = output.toObject(), script = one.value("scriptPubKey").toObject();
            const auto address = script.value("address").toString();
            const auto amount = exactAtomicField(one, "value");
            const auto known = addressScript(address, core::PgnTestnetAddressPolicy()) + addressScript(address, core::BasePgnAddressPolicy());
            if (address.isEmpty() || !amount) usual = false; // a text written in the chain, for example
            else if (!one.value("ischange").toBool()) {
                payment.outputs.append({address, *amount});
                usual = usual && known == script.value("hex").toString(); // what is signed is compared with it
            } else if (payment.change.isEmpty()) payment.change = address;
            else usual = false;
            if (scripts.contains(script.value("hex").toString())) usual = false; // Core prepares one line for each address
            scripts.insert(script.value("hex").toString());
        }
        if (!usual || payment.outputs.isEmpty()) return reply({}, QString(speedup::Unusual));
        payment.fee = -*fee;
        payment.rate = (payment.fee * 1000 + payment.vsize - 1) / payment.vsize;
        request("getmempoolentry", {txid}, [request, payment, reply](QJsonValue value, QString error) {
            if (!error.isEmpty()) return reply({}, coreErrorCode(error) == -5 ? QString(speedup::NotHeld) : QString(speedup::Silent));
            if (value.toObject().value("descendantcount").toInteger(1) > 1) return reply({}, QString(speedup::Followed));
            request("getmempoolinfo", {}, [payment, reply](QJsonValue value, QString error) {
                if (!error.isEmpty()) return reply({}, QString(speedup::Silent));
                const auto info = value.toObject();
                const auto floor = speedup::atomsPerKvb(std::max(info.value("mempoolminfee").toDouble(), info.value("minrelaytxfee").toDouble()));
                const auto step = speedup::atomsPerKvb(info.value("incrementalrelayfee").toDouble(info.value("minrelaytxfee").toDouble()));
                auto found = payment;
                found.lowest = std::max(floor, payment.rate + step + 1);
                reply(found, {});
            });
        });
    });
}
// atomsPerKvb empty: PGN Core's own choice for today, and never less than twice what the payment offers now.
inline void planFasterPayment(const WalletRequest& request, const WaitingPayment& payment, std::optional<qint64> atomsPerKvb, PlanReply reply)
{
    QJsonArray outputs;
    for (const auto& output : payment.outputs) outputs.append(QJsonObject{{output.address, formatAtomicPgn(output.amount)}});
    // Coins that are in a block only: the change of the former version will never exist.
    QJsonObject options{{"add_inputs", true}, {"minconf", 1}, {"replaceable", true}};
    if (!payment.change.isEmpty()) options.insert("changeAddress", payment.change);
    if (atomsPerKvb) options.insert("fee_rate", feeRateText(*atomsPerKvb));
    request("walletcreatefundedpsbt", {payment.inputs, outputs, 0, options, false}, [request, payment, atomsPerKvb, reply = std::move(reply)](QJsonValue value, QString error) {
        const auto twice = std::max(payment.lowest, 2 * payment.rate);
        const auto answer = value.toObject();
        const auto fee = exactAtomicField(answer, "fee").value_or(-1);
        // The first question only asks for an opinion: whatever comes of it, twice the present fee is asked next.
        if (!atomsPerKvb && (!error.isEmpty() || fee * 1000 < twice * payment.vsize)) return planFasterPayment(request, payment, twice, reply);
        if (!error.isEmpty()) return reply({}, error.contains("Insufficient funds", Qt::CaseInsensitive) ? QString(speedup::NothingLeft) : error);
        PaymentPlan plan{payment.outputs, fee, answer.value("psbt").toString(), {}, {}};
        if (plan.psbt.isEmpty() || plan.fee <= payment.fee) return reply({}, "PGN Core prepared no higher fee.");
        for (const auto& input : payment.inputs) plan.replaces.insert(input.toObject().value("txid").toString() + ':' + QString::number(input.toObject().value("vout").toInteger()));
        recountFee(request, plan, reply);
    });
}
}
