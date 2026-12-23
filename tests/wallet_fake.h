#pragma once
#include "wallet/exact_rpc_money.h"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <functional>

// A PGN Core wallet made of answers: no Core, no key, no network.
struct FakeCore {
    using Done = std::function<void(QJsonValue, QString)>;
    QString name = "PGN", tip = "tip1", sendError, feeError, silence; // silence: this method never answers
    bool reachable = true, locked{}, waits{}; // waits: the answer to a payment comes when the test calls `held`
    Done held;
    qint64 trusted = 128463517420194LL, pending = 0, immature = 1714285714286LL, fee = 15300;
    QJsonArray entries;
    QJsonArray addresses;
    QList<QJsonArray> sent;
    QStringList asked;
    static QJsonObject exact(const QJsonObject& fields) { return {{"_pgn_atomic", fields}}; }
    static QJsonObject entry(const QString& category, qint64 amount, const QString& address, qint64 time, int confirmations, const QString& txid)
    {
        QJsonObject money{{"amount", QString::number(amount)}};
        if (category == "send") money.insert("fee", "-15300");
        return {{"category", category}, {"address", address}, {"time", time}, {"confirmations", confirmations}, {"txid", txid}, {"vout", 0},
                {"blockhash", confirmations > 0 ? QString("0000a1b2c3d4e5f6").repeated(4) : QString()}, {"blockheight", 900 - confirmations}, {"_pgn_atomic", money}};
    }
    void answer(const QString& method, const QJsonArray& args, const Done& done)
    {
        asked.append(method);
        if (method == silence) return;
        if (!reachable) return done({}, "Core RPC read failed (1): Connection refused");
        if (method == "getwalletinfo") {
            QJsonObject info{{"walletname", name}, {"txcount", entries.size()}, {"private_keys_enabled", true}, {"lastprocessedblock", QJsonObject{{"hash", tip}, {"height", 900}}}};
            if (locked) info.insert("unlocked_until", 0);
            return done(info, {});
        }
        if (method == "getbalances")
            return done(QJsonObject{{"mine", exact({{"trusted", QString::number(trusted)}, {"untrusted_pending", QString::number(pending)}, {"immature", QString::number(immature)}})}}, {});
        if (method == "listtransactions") {
            QJsonArray page;
            for (int i = args[2].toInt(); i < std::min<int>(int(entries.size()), args[2].toInt() + args[1].toInt()); ++i) page.append(entries[i]);
            return done(page, {});
        }
        if (method == "listreceivedbyaddress") return done(addresses, {});
        if (method == "validateaddress") return done(QJsonObject{{"isvalid", true}}, {});
        if (method == "walletcreatefundedpsbt") return feeError.isEmpty() ? done(exact({{"fee", QString::number(fee)}}), {}) : done({}, feeError);
        if (method == "sendtoaddress") {
            sent.append(args);
            if (waits) { held = done; return; }
            if (!sendError.isEmpty()) return done({}, sendError);
            const auto txid = QString::number(0xabc000 + sent.size(), 16).rightJustified(64, '7');
            entries.prepend(entry("send", -pgn::wallet::parsePgnTransfer(args[1].toString()).value_or(0), args[0].toString(), QDateTime::currentSecsSinceEpoch(), 0, txid));
            tip += "+";
            return done(txid, {});
        }
        done({}, "Unexpected " + method);
    }
    std::function<void(const QString&, const QJsonArray&, Done)> request()
    {
        return [this](const QString& method, const QJsonArray& args, Done done) { answer(method, args, done); };
    }
};
