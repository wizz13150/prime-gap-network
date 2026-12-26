#pragma once
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStringList>
#include <QUrl>
#include <algorithm>

namespace pgn::wallet {
// The neighbours this node reached last time, called again as it opens. On a small network most of the addresses Core
// remembers no longer answer: it tried them one after the other, 11 to 17 s before the first neighbour (WIZZ, 26 Dec
// 2026). Core keeps looking for others by itself; nothing here is trusted, an address is only a place to knock at.
class KnownNeighbours {
public:
    static constexpr int Kept = 4;
    KnownNeighbours(QString file, QString genesis, QStringList configured)
        : file_(std::move(file)), genesis_(std::move(genesis)), configured_(std::move(configured))
    {
        QFile saved(file_);
        if (!saved.open(QIODevice::ReadOnly) || saved.size() > 4096) return;
        const auto value = QJsonDocument::fromJson(saved.readAll()).object();
        if (value.value("genesis").toString() != genesis_) return;
        for (const auto& address : value.value("addresses").toArray()) keep(address.toString(), known_);
    }
    const QStringList& addresses() const { return known_; }

    // Core's getpeerinfo. Only peers this node called itself: the port of a peer that called us is not one it listens on.
    // The oldest connections first; the ones that left stay behind them, as far as there is room.
    void observe(const QJsonArray& peers)
    {
        QList<QPair<qint64, QString>> reached;
        for (const auto& row : peers) {
            const auto peer = row.toObject();
            if (!peer.value("inbound").toBool(true) && peer.value("pgn_announced_height").toInteger(-1) >= 0)
                reached.append({peer.value("conntime").toInteger(), peer.value("addr").toString()});
        }
        std::sort(reached.begin(), reached.end());
        QStringList now;
        for (const auto& [since, address] : std::as_const(reached)) keep(address, now);
        for (const auto& address : std::as_const(known_)) keep(address, now);
        if (now == known_) return;
        known_ = now;
        QSaveFile saved(file_);
        if (!saved.open(QIODevice::WriteOnly)) return;
        saved.write(QJsonDocument(QJsonObject{{"genesis", genesis_}, {"addresses", QJsonArray::fromStringList(known_)}}).toJson());
        saved.commit();
    }

private:
    // An IP address and its port, nothing else: this text becomes an argument of Core.
    void keep(const QString& address, QStringList& list) const
    {
        const QUrl url("//" + address, QUrl::StrictMode);
        const QHostAddress host(url.host());
        if (list.size() >= Kept || list.contains(address) || configured_.contains(address) || url.port() <= 0 ||
            host.isNull() || host.isLoopback() || url.authority() != address)
            return;
        list.append(address);
    }

    QString file_, genesis_;
    QStringList configured_, known_;
};
}
