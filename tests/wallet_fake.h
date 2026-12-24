#pragma once
#include "wallet/prepared_payment.h"
#include "wallet/wallet_refusals.h"
#include <algorithm>
#include "wallet/exact_rpc_money.h"
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "wallet/address_check.h"
#include <functional>

// A PGN Core wallet made of answers: no Core, no key, no network.
struct FakeCore {
    using Done = std::function<void(QJsonValue, QString)>;
    QString name = "PGN", tip = "tip1", sendError, feeError, silence, failure; // silence: this method never answers; failure: it answers with an error
    QString made; // the next receiving address
    bool reachable = true, locked{}, unlocked{}, waits{}; // waits: the answer to a payment comes when the test calls `held`
    Done held;
    QJsonArray coins, inputs; // of listunspent; those asked by the last payment
    qint64 trusted = 128463517420194LL, pending = 0, immature = 1714285714286LL, fee = 15300;
    QJsonArray entries;
    QJsonArray addresses;
    QList<QJsonArray> sent;
    QStringList asked;
    // How a payment goes: a passphrase to give, an answer that gets lost (Leaves: the payment is gone; Vanishes: it is not).
    enum class Loss { None, Leaves, Vanishes } loss{};
    QString passphrase = "open sesame";
    bool open{};
    QJsonObject options; // of the last payment prepared
    struct Draft { QList<std::pair<QString, qint64>> outputs; qint64 fee{}; QJsonArray inputs; };
    QHash<QString, Draft> drafts;
    QHash<QString, QString> prepared; // the text of a prepared payment, and its draft
    qsizetype reward = 60000; // bytes of rosettes and reports written in the block a coin comes from
    static QByteArray little(quint64 value, int bytes)
    {
        QByteArray out;
        for (int i = 0; i < bytes; ++i) out.append(char(value >> (8 * i)));
        return out;
    }
    static QByteArray lengthOf(qsizetype value) { return value < 253 ? little(value, 1) : value < 65536 ? char(253) + little(value, 2) : char(254) + little(value, 4); }
    static QByteArray field(const QByteArray& bytes) { return lengthOf(bytes.size()) + bytes; }
    static QByteArray output(qint64 amount, const QByteArray& script) { return little(quint64(amount), 8) + field(script); }
    // As PGN Core writes it (BIP 174). The first coin holds everything and comes with the whole transaction that made it, a
    // reward of a Gold block; the others hold nothing and come alone.
    QString preparedText(const Draft& draft) const
    {
        const QByteArray none("\0", 1), script(22, 'k'), final(4, char(255));
        QByteArray inputs, coins, outputs = output(1, script);
        qint64 sum = 1 + draft.fee + hiddenFee;
        for (const auto& [to, amount] : draft.outputs) { sum += amount; outputs += output(amount, script); }
        for (qsizetype i = 0; i < draft.inputs.size(); ++i) {
            const int at = draft.inputs[i].toObject().value("vout").toInt();
            QByteArray from(32, char('a' + i % 20));
            if (i) coins += field("\1") + field(output(0, script));
            else {
                QByteArray made = little(2, 4) + little(1, 1) + QByteArray(32, 0) + final + field("height") + final + lengthOf(at + 2);
                for (int k = 0; k <= at; ++k) made += output(k == at ? sum : 7, script);
                made += output(0, QByteArray(reward, 'r')) + little(0, 4);
                from = pgn::wallet::prepared::identity(made);
                coins += field(none) + field(made);
            }
            coins += none;
            inputs += from + little(quint64(at), 4) + none + final;
        }
        const auto payment = little(2, 4) + lengthOf(draft.inputs.size()) + inputs + lengthOf(draft.outputs.size() + 1) + outputs + little(0, 4);
        return QString::fromLatin1((QByteArray("psbt\xff") + field(none) + field(payment) + none + coins + QByteArray(draft.outputs.size() + 1, 0)).toBase64());
    }
    bool relayed{};    // another node has asked for the waiting payments
    QStringList known; // transactions of the wallet
    QStringList evicted; // of the wallet, and no longer held by the node
    QString inMempool; // one that the node holds and the wallet does not know
    int forgets{};     // so many answers "unknown" before the right one
    std::function<QString(const QString&)> spell = [](const QString& address) { return address; }; // how this Core writes an address
    QString changeTo;     // the address of the change, when a payment has some
    int followers{};      // payments that spend the change of the one asked
    qint64 hiddenFee{};   // a node that announces less than its payment costs
    bool swaps{};         // a signer gone wrong: it leaves out the coins it was given
    QStringList replaced; // drafts whose place was taken
    // The draft sent that spends one of these coins, and still holds its place.
    QString holder(const QJsonArray& coins, const QString& but = {}) const
    {
        for (const auto& one : sent) {
            const auto id = one[0].toString();
            if (id == but || replaced.contains(id)) continue;
            for (const auto& coin : drafts.value(id).inputs) for (const auto& other : coins)
                if (coin.toObject().value("txid") == other.toObject().value("txid") && coin.toObject().value("vout") == other.toObject().value("vout")) return id;
        }
        return {};
    }
    static QString txidOf(const QString& draft) { return draft.sliced(5).rightJustified(64, '7'); }
    // An answer exactly as the real Core writes it, read by the same code as in Horizon.
    static QJsonValue told(const QString& method, const QByteArray& result)
    {
        const auto whole = QByteArray("{\"id\":\"fake\",\"result\":") + result + '}';
        return pgn::wallet::annotateExactRpcMoney(whole, "fake", method, QJsonDocument::fromJson(whole).object().value("result")).value;
    }
    static QJsonObject exact(const QJsonObject& fields) { return {{"_pgn_atomic", fields}}; }
    static QJsonObject entry(const QString& category, qint64 amount, const QString& address, qint64 time, int confirmations, const QString& txid)
    {
        QJsonObject money{{"amount", QString::number(amount)}};
        if (category == "send") money.insert("fee", "-15300");
        return {{"category", category}, {"address", address}, {"time", time}, {"timereceived", time}, {"confirmations", confirmations}, {"txid", txid}, {"vout", 0},
                {"blockhash", confirmations > 0 ? QString("0000a1b2c3d4e5f6").repeated(4) : QString()}, {"blockheight", 900 - confirmations}, {"_pgn_atomic", money}};
    }
    QList<std::pair<QString, qint64>> paidTo(int at) const { return drafts[sent[at][0].toString()].outputs; } // what really left
    void answer(const QString& method, const QJsonArray& args, const Done& done)
    {
        asked.append(method);
        if (method == silence) return;
        if (method == failure) return done({}, "Core RPC read failed");
        if (!reachable) return done({}, "Core RPC read failed (1): Connection refused");
        if (method == "getwalletinfo") {
            QJsonObject info{{"walletname", name}, {"txcount", entries.size()}, {"private_keys_enabled", true}, {"lastprocessedblock", QJsonObject{{"hash", tip}, {"height", 900}}}};
            if (locked || unlocked) info.insert("unlocked_until", unlocked ? 9999999999LL : 0LL);
            return done(info, {});
        }
        if (method == "getbalances")
            return done(QJsonObject{{"mine", exact({{"trusted", QString::number(trusted)}, {"untrusted_pending", QString::number(pending)}, {"immature", QString::number(immature)}})}}, {});
        if (method == "listtransactions") {
            QJsonArray page;
            for (int i = args[2].toInt(); i < std::min<int>(int(entries.size()), args[2].toInt() + args[1].toInt()); ++i) page.append(entries[i]);
            return done(page, {});
        }
        if (method == "getnewaddress") return done(made, {});
        if (method == "signmessage") return locked && !open ? done({}, "Core RPC error (-13): Error: Please enter the wallet passphrase with walletpassphrase first.") : done("signed:" + args[0].toString().left(12) + ':' + args[1].toString(), {});
        if (method == "verifymessage") return done(args[1].toString() == "signed:" + args[0].toString().left(12) + ':' + args[2].toString(), {});
        if (method == "listunspent") return done(coins, {});
        if (method == "listreceivedbyaddress") return done(addresses, {});
        if (method == "validateaddress") return done(QJsonObject{{"isvalid", true}}, {});
        if (method == "walletcreatefundedpsbt") {
            if (!feeError.isEmpty()) return done({}, feeError);
            options = args[3].toObject();
            Draft draft;
            // An ordinary payment weighs 141 bytes, and 31 more for each further recipient.
            draft.fee = options.contains("fee_rate") ? qint64(options.value("fee_rate").toString().toDouble() * (110 + 31 * args[1].toArray().size())) : fee;
            qint64 sum = 0;
            for (const auto& entry : args[1].toArray()) {
                const auto output = entry.toObject();
                draft.outputs.append({output.keys().first(), pgn::wallet::parsePgnTransfer(output.begin().value().toString()).value_or(0)});
                sum += draft.outputs.last().second;
            }
            if (const auto from = options.value("subtractFeeFromOutputs").toArray(); !from.isEmpty()) draft.outputs[from.first().toInt()].second -= draft.fee;
            else sum += draft.fee;
            inputs = args[0].toArray();
            qint64 most = inputs.isEmpty() ? trusted : 0;
            draft.inputs = inputs.isEmpty() ? QJsonArray{QJsonObject{{"txid", QString::number(0xc0000 + drafts.size(), 16).rightJustified(64, '8')}, {"vout", 1}}} : inputs;
            // Another version of a payment: what the first one took can be used again, and other coins if they are allowed.
            if (const auto former = holder(draft.inputs); !former.isEmpty()) {
                most += options.value("add_inputs").toBool() ? trusted : 0;
                for (const auto& [to, amount] : drafts[former].outputs) most += amount;
                most += drafts[former].fee;
            }
            for (const auto& input : inputs) for (const auto& coin : coins)
                if (coin.toObject().value("txid") == input.toObject().value("txid")) most += pgn::wallet::exactAtomicField(coin.toObject(), "amount").value_or(0);
            if (sum > most) return done({}, "Core RPC error (-4): Insufficient funds");
            const auto id = "draft" + QString::number(0xd0000 + drafts.size(), 16);
            drafts.insert(id, draft);
            auto answer = exact({{"fee", QString::number(draft.fee)}});
            const auto text = preparedText(draft);
            prepared.insert(text, id);
            answer.insert("psbt", text);
            return done(answer, {});
        }
        if (method == "walletpassphrase") {
            open = args[0].toString() == passphrase;
            return open ? done(QJsonValue::Null, {}) : done({}, "Core RPC error (-14): Error: The wallet passphrase entered was incorrect.");
        }
        if (method == "walletlock") { open = false; return done(QJsonValue::Null, {}); }
        if (method == "walletprocesspsbt") {
            if (locked && !open) return done({}, "Core RPC error (-13): Error: Please enter the wallet passphrase with walletpassphrase first.");
            return done(QJsonObject{{"psbt", args[0]}, {"complete", true}, {"hex", prepared.value(args[0].toString())}}, {});
        }
        if (method == "decoderawtransaction") {
            QJsonArray outputs;
            const auto line = [&](const QString& to, qint64 amount) {
                auto output = exact({{"value", QString::number(amount)}});
                // Like the real Core: the script, and the address in its other spelling.
                const auto script = pgn::wallet::addressScript(to, pgn::core::PgnTestnetAddressPolicy());
                output.insert("scriptPubKey", QJsonObject{{"address", script.isEmpty() ? to : spell(to)}, {"hex", script}});
                outputs.append(output);
            };
            line("change", 1);
            for (const auto& [to, amount] : drafts[args[0].toString()].outputs) line(to, amount);
            return done(QJsonObject{{"txid", txidOf(args[0].toString())}, {"vout", outputs}, {"vin", swaps ? QJsonArray{} : drafts[args[0].toString()].inputs}}, {});
        }
        if (method == "sendrawtransaction") {
            sent.append(args);
            if (waits) { held = done; return; }
            if (!sendError.isEmpty()) return done({}, sendError);
            const auto id = args[0].toString();
            if (loss != Loss::Vanishes) {
                if (const auto former = holder(drafts[id].inputs, id); !former.isEmpty()) {
                    for (qsizetype i = 0; i < entries.size(); ++i) {
                        auto one = entries[i].toObject();
                        if (one.value("txid") != txidOf(former)) continue;
                        if (one.value("confirmations").toInt() > 0) return done({}, "Core RPC error (-25): bad-txns-inputs-missingorspent");
                        one.insert("mempoolconflicts", QJsonArray{txidOf(id)});
                        one.insert("walletconflicts", QJsonArray{txidOf(id)});
                        entries[i] = one;
                    }
                    for (const auto& [to, amount] : drafts[former].outputs) trusted += amount;
                    trusted += drafts[former].fee;
                    known.removeAll(txidOf(former));
                    evicted.append(txidOf(former));
                    replaced.append(former);
                }
                known.append(txidOf(id));
                for (const auto& [to, amount] : drafts[id].outputs) { auto line = entry("send", -amount, spell(to), QDateTime::currentSecsSinceEpoch(), 0, txidOf(id)); if (drafts[id].fee != 15300) line.insert("_pgn_atomic", QJsonObject{{"amount", QString::number(-amount)}, {"fee", QString::number(-drafts[id].fee)}}); entries.prepend(line); trusted -= amount; }
                trusted -= drafts[id].fee;
                tip += "+";
            }
            if (loss != Loss::None) return done({}, "Core RPC read failed (4): Socket operation timed out");
            return done(txidOf(id), {});
        }
        if (method == "gettransaction" && args[1].toBool()) {
            for (auto it = drafts.cbegin(); it != drafts.cend(); ++it) if (txidOf(it.key()) == args[0].toString()) {
                QJsonObject first;
                for (const auto& one : entries) if (one.toObject().value("txid") == args[0]) { first = one.toObject(); break; }
                if (first.isEmpty()) break;
                QJsonArray outputs;
                const auto line = [&](const QString& to, qint64 amount, bool change) {
                    auto output = exact({{"value", QString::number(amount)}});
                    output.insert("scriptPubKey", QJsonObject{{"address", spell(to)}, {"hex", pgn::wallet::addressScript(to, pgn::core::PgnTestnetAddressPolicy())}});
                    if (change) output.insert("ischange", true);
                    outputs.append(output);
                };
                if (!changeTo.isEmpty()) line(changeTo, 1, true);
                for (const auto& [to, amount] : it->outputs) line(to, amount, false);
                auto answer = exact({{"fee", QString::number(-it->fee)}});
                for (const auto* key : {"txid", "confirmations", "mempoolconflicts"}) answer.insert(key, first.value(key));
                answer.insert("details", QJsonArray{QJsonObject{{"abandoned", first.value("abandoned")}}});
                answer.insert("decoded", QJsonObject{{"vsize", 110 + 31 * it->outputs.size()}, {"vin", it->inputs}, {"vout", outputs}});
                return done(answer, {});
            }
            return done({}, "Core RPC error (-5): Invalid or non-wallet transaction id");
        }
        if (method == "gettransaction")
            return forgets-- <= 0 && known.contains(args[0].toString()) ? done(QJsonObject{{"txid", args[0]}, {"confirmations", 0}}, {}) : done({}, "Core RPC error (-5): Invalid or non-wallet transaction id");
        if (method == "getmempoolentry") {
            const auto txid = args[0].toString();
            const bool here = known.contains(txid) || inMempool == txid || std::ranges::any_of(entries, [&](const QJsonValue& one) { return one.toObject().value("txid") == txid; });
            return here && !evicted.contains(txid) ? done(QJsonObject{{"unbroadcast", !relayed}, {"descendantcount", 1 + followers}}, {}) : done({}, "Core RPC error (-5): Transaction not in mempool");
        }
        if (method == "getmempoolinfo") return done(QJsonObject{{"mempoolminfee", 0.000001}, {"minrelaytxfee", 0.000001}, {"incrementalrelayfee", 0.000001}}, {});
        done({}, "Unexpected " + method);
    }
    // A block arrives: every coin has one confirmation more, and a reward is released at its 101st.
    void block()
    {
        for (qsizetype i = 0; i < entries.size(); ++i) {
            auto one = entries[i].toObject();
            const int confirmations = one.value("confirmations").toInt() + 1;
            one.insert("confirmations", confirmations);
            if (one.value("category") == "immature" && confirmations >= 101) {
                one.insert("category", "generate");
                const auto amount = pgn::wallet::exactAtomicField(one, "amount").value_or(0);
                trusted += amount;
                immature -= amount;
            }
            entries[i] = one;
        }
        tip += "+";
    }
    std::function<void(const QString&, const QJsonArray&, Done)> request()
    {
        return [this](const QString& method, const QJsonArray& args, Done done) { answer(method, args, done); };
    }
};
// A Mining wallet made of answers: coins of equal size, eight at most in one payment.
struct FakeMining {
    using Done = FakeCore::Done;
    int coins = 5;
    qint64 coin = 1714285714286LL;
    int busy = 0;         // so many quotes find it reading the chain
    int changes = 0;      // so many commits find that a block has arrived since the quote
    bool silent{}, saved{}; // silent: signed and saved, and no answer from the network
    enum class Stop { None, BeforeSigning, AfterSending } stop{}; // its program ends without a word
    QList<QJsonObject> paid;
    QString last; // the payment it keeps: the last one it signed
    QJsonArray entries; // it knows blocks only: a payment is here once confirmed
    static QJsonValue holds(bool payment) { return QJsonObject{{"pending", payment}}; }
    qint64 balance() const { return coins * coin; }
    static qint64 feeOf(qint64 inputs) { return (20000 * (200 + (inputs - 1) * 69) + 999) / 1000; }
    void answer(const QString& method, const QJsonArray& args, const Done& done)
    {
        if (method == "getwalletinfo") return done(QJsonObject{{"account_status", "Wallet keys protected on this computer"}, {"payment_pending", saved}}, {});
        if (method == "getbalances") return done(QJsonObject{{"mine", FakeCore::exact({{"trusted", QString::number(balance())}, {"immature", "0"}})}}, {});
        if (method == "listreceivedbyaddress") return done(QJsonArray{QJsonObject{{"address", "tpgn1qmining"}, {"_pgn_atomic", QJsonObject{{"amount", "0"}}}}}, {});
        if (method == "listtransactions") return done(entries, {});
        if (method == "quotePayment") {
            if (busy > 0) { --busy; return done({}, pgn::wallet::refusal::MiningBusy); }
            if (saved) return done({}, "Retry the saved payment before creating another.");
            const auto amount = args[1].toString().toLongLong();
            for (int inputs = 1; inputs <= std::min(coins, 8); ++inputs)
                if (amount + feeOf(inputs) <= inputs * coin)
                    return done(QJsonObject{{"recipient", args[0]}, {"amount_atomic", args[1]}, {"fee_atomic", QString::number(feeOf(inputs))}, {"inputs", inputs}}, {});
            return done({}, "The amount and fee are unavailable within the wallet's eight-input limit.");
        }
        if (method == "commitPayment") {
            if (changes > 0) { --changes; return done(holds(saved), "The network changed. Review the payment again."); }
            if (saved) return done(holds(true), "Retry the saved payment before creating another.");
            if (stop == Stop::BeforeSigning) return done({}, "The wallet operation was interrupted.");
            paid.append(args[0].toObject());
            static int signedPayments = 0xf00; // no two payments ever have the same number, whatever the wallet
            last = QString::number(++signedPayments, 16).rightJustified(64, '5');
            if (silent) { saved = true; return done(holds(true), "Payment saved. Retry to check or relay the same transaction."); }
            if (stop == Stop::AfterSending) return done({}, "The wallet operation was interrupted.");
            return done(last, {});
        }
        if (method == "retryPayment") {
            if (last.isEmpty()) return done(holds(false), "There is no saved payment to retry.");
            if (silent) return done(holds(true), "Payment saved. Retry to check or relay the same transaction.");
            saved = false;
            return done(last, {});
        }
        done({}, "Unexpected " + method);
    }
    std::function<void(const QString&, const QJsonArray&, Done)> request()
    {
        return [this](const QString& method, const QJsonArray& args, Done done) { answer(method, args, done); };
    }
};
