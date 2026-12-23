#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>
#include <algorithm>
#include <optional>

namespace pgn::app {

inline constexpr auto GoldTestnetGenesis =
    "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd";

// Every Gold Full Node accepts and discovers peers. A host that only listens
// behind its local TLS relay keeps that listener and its configured peers.
// A node that meets its peers directly, not through a relay on this computer or the loopback only.
inline bool fullNodeMeetsPeersDirectly(bool gold, int relayPort, int rpcPort, bool loopbackOnly)
{
    const bool localRelay = relayPort > 0 && relayPort <= 65535 && relayPort != rpcPort;
    return gold && !localRelay && !loopbackOnly;
}

// A full node of the issuer-free chain keeps our Core's own default (mapport.h: DEFAULT_NATPMP): it asks
// its router (PCP or NAT-PMP) to open its P2P port, so a node behind a home router can be reached and the
// network has more than one door (Alex, 8 Dec 2026). No argument is passed, so the Core still turns the
// mapping off by itself for a user who set a proxy. Older chains, and a node kept to this computer, never ask.
inline QStringList fullNodePortMappingArguments(bool issuerFree, bool meetsPeersDirectly)
{
    if (issuerFree && meetsPeersDirectly) return {};
    return {QStringLiteral("-natpmp=0")};
}

inline QStringList fullNodePeerArguments(bool gold, int relayPort, int rpcPort, const QStringList& peers,
                                         bool loopbackOnly)
{
    const bool localRelay = relayPort > 0 && relayPort <= 65535 && relayPort != rpcPort;
    const bool nativePeers = fullNodeMeetsPeersDirectly(gold, relayPort, rpcPort, loopbackOnly);
    QStringList arguments{nativePeers || localRelay ? "-listen=1" : "-listen=0",
                          nativePeers ? "-discover=1" : "-discover=0"};
    if (localRelay) arguments.append("-bind=127.0.0.1:" + QString::number(relayPort));
    const QString peerArgument = nativePeers ? "-addnode=" : "-connect=";
    for (const auto& peer : peers) arguments.append(peerArgument + peer);
    if (loopbackOnly && peers.isEmpty()) arguments.append("-connect=0");
    return arguments;
}

// A gateway that ends by itself within a minute of its start is restarted after a growing delay:
// 2.5 s, 5 s, 10 s, 20 s, 40 s, then every 60 s. Before, a crashing gateway was restarted every 2.5 s
// without end (code audit, interface M21). A minute of normal running resets the count.
// A full node that has no serve.json yet serves its own Gold work on this port; the peers
// of the network look for each other's gateways here (work peer discovery).
inline constexpr int GoldGatewayOwnedPort = 30330;
inline constexpr qint64 GoldGatewayStableRunMs = 60'000;
// The capability probe of the engine: how long one may take, and when a failed one is tried again.
inline constexpr int GoldGatewayProbeTimeoutMs = 20'000;
inline constexpr int GoldGatewayProbeRetryMs = 30'000;

// A node that is slow to answer is still the same node. Horizon used to stop its own gateway at the first silence
// (ALEX, 23 Dec 2026, 02:32: node busy for 10 s, gateway stopped, started again, and asking the busy node everything
// once more). The gateway stays through two minutes of silence; another node behind the same port still ends it at once.
class GoldGatewayCoreSilence {
public:
    static constexpr qint64 PatienceMs = 120'000;
    bool tooLong(bool answered, qint64 nowMs)
    {
        if (answered) {
            since_ = -1;
            return false;
        }
        if (since_ < 0) since_ = nowMs;
        return nowMs - since_ >= PatienceMs;
    }

private:
    qint64 since_ = -1;
};

inline qint64 goldGatewayRetryDelayMs(int quickExits)
{
    if (quickExits <= 0) return 0;
    constexpr qint64 first = 2'500, longest = 60'000;
    return quickExits > 5 ? longest : std::min(longest, first << (quickExits - 1));
}

// Horizon writes the gateway's output to gateway.log in its state folder, so that folder must exist
// before the start: Qt refuses to start a process whose output file cannot be opened. A new install
// has no such folder yet, and its gateway never started (Sandbox test of Beta 71, 8 Dec 2026).
// The folder is created; a link in its place is refused, like the files the gateway keeps there.
inline bool prepareGoldGatewayDirectory(const QString& directory)
{
    if (directory.isEmpty() || !QDir().mkpath(directory)) return false;
    const QFileInfo folder(directory);
    return folder.isDir() && !folder.isSymLink() && !folder.isJunction();
}

inline QJsonObject readGoldHostConfig(const QString& directory, const QString& genesis)
{
    const QFileInfo descriptor(QDir(directory).filePath(QStringLiteral("serve.json")));
    if (!descriptor.isFile() || descriptor.isSymLink() || descriptor.isJunction() ||
        descriptor.size() <= 0 || descriptor.size() > 4096 || genesis.isEmpty()) return {};
    QFile file(descriptor.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto raw = file.read(4097);
    if (raw.size() > 4096 || file.error() != QFile::NoError) return {};
    const auto config = QJsonDocument::fromJson(raw).object();
    if (config.value("schema") != "PGN_HORIZON_GOLD_GATEWAY_V1" || config.value("genesis") != genesis) return {};
    return config;
}

// Plan 81: the neighbour relay rides on Core's private Work transport, which Core keeps off by
// default. A Gold full node that turns the relay on in serve.json must also open that transport,
// or the engine finds no Work neighbours and the relay stays silent.
// Plan 81: the issuer-free geneses (SELF_RESERVATION in gold_chain_rules.py). With no issuer, a node's
// reservations and the open audit dialogue travel only neighbour to neighbour, so Core's Work
// transport is part of the chain there, not an option of serve.json.
inline bool issuerFreeGenesis(const QString& genesis)
{
    for (const auto* listed : {"1042aed3beff69a19b9aad347c404fb6a3ce7517b69df7f3a7ea67c1369254c5",
                               "27fef3c54116e76f87e0060df9af1cab3126dfba47673e173e89176feabfa5d2",
                               "093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5",
                               "61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c",
                               "1b003fb550073a25d2f0ad9d7d4c372097be09f91073b7486c51d917d7b2c4f3",
                               "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"}) {
        if (genesis.compare(QLatin1String(listed), Qt::CaseInsensitive) == 0) return true;
    }
    return false;
}

// An issuer-free chain is found like Bitcoin: a node with an empty address book tries the first
// contacts compiled into its Core (pgn/first_contact_seeds.h), then learns the others from them.
// Older chains keep their own entry points, so their Core still starts without that list.
inline QString fullNodeSeedArgument(bool issuerFree)
{
    return issuerFree ? QStringLiteral("-fixedseeds=1") : QStringLiteral("-fixedseeds=0");
}

inline QStringList fullNodeWorkTransportArguments(bool gold, const QJsonObject& config, bool issuerFree = false)
{
    if (!gold) return {};
    if (!issuerFree && config.value("neighbour_relay") != QJsonValue(true)) return {};
    return {QStringLiteral("-pgnworkp2p=1")};
}

inline std::optional<QStringList> goldGatewayFeatureArguments(const QJsonObject& config)
{
    QStringList arguments;
    // neighbour_relay (plan 81): Work pieces also travel neighbour to neighbour; engine 95 and later only.
    for (const auto& name : {QStringLiteral("gold_plan_renewal"), QStringLiteral("gold_rosettes"), QStringLiteral("common_owned_work"),
                             QStringLiteral("neighbour_relay")}) {
        const auto value = config.value(name);
        if (value.isUndefined()) continue;
        if (!value.isBool()) return {};
        if (value.toBool()) {
            auto option = name;
            arguments.append("--" + option.replace('_', '-'));
        }
    }

    const auto value = config.value("early_audit");
    if (value.isUndefined()) return arguments;
    if (!value.isObject()) return {};
    const auto audit = value.toObject();
    const QString wallet = audit.value("wallet").toString();
    const QString address = audit.value("address").toString();
    static const QRegularExpression walletName("\\A[a-zA-Z0-9_-]{1,64}\\z");
    static const QRegularExpression addressText("\\A[a-zA-Z0-9]{1,128}\\z");
    static const QRegularExpression pinText("\\A[0-9a-f]{64}\\z");
    if (!walletName.match(wallet).hasMatch() || !addressText.match(address).hasMatch()) return {};
    arguments += {"--early-audit-wallet", wallet, "--early-audit-address", address};
    const auto peers = audit.value("peers");
    if (peers.isUndefined()) return arguments;
    if (!peers.isArray() || peers.toArray().size() > 3) return {};
    for (const auto& peer : peers.toArray()) {
        const auto descriptor = peer.toObject();
        const QString origin = descriptor.value("origin").toString();
        const QString pin = descriptor.value("pin").toString();
        const QUrl url(origin, QUrl::StrictMode);
        if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty()
            || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment()
            || (!url.path().isEmpty() && url.path() != "/") || !pinText.match(pin).hasMatch()) return {};
        arguments += {"--early-audit-peer", origin, pin};
    }
    return arguments;
}

} // namespace pgn::app
