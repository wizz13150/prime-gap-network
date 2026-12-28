#pragma once

#include "app/horizon_gold_host_config.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSslCertificate>
#include <QSslKey>
#include <QUrl>
#include <algorithm>

namespace pgn::app {

inline bool validLightGateway(const QUrl& origin, const QString& pin)
{
    static const QRegularExpression hash(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    return hash.match(pin).hasMatch() && origin.isValid() && origin.scheme() == "https" &&
           !origin.host().isEmpty() && !origin.authority().contains('@') && !origin.hasQuery() &&
           !origin.hasFragment() && (origin.path().isEmpty() || origin.path() == "/") &&
           origin.port() != 0;
}

// `asked`: the architecture the profile names for this card.
inline QString lightProfileGpu(const QProcessEnvironment& environment, int* asked = nullptr)
{
    const auto path = environment.value("PGN_HORIZON_LIGHT_PROFILE");
    const QFileInfo info(path);
    QFile file(path);
    constexpr qint64 profileLimit = 4096;
    if (!info.isFile() || info.isSymLink() || info.isJunction() || !file.open(QIODevice::ReadOnly))
        return {};
    const auto raw = file.read(profileLimit + 1);
    if (raw.size() > profileLimit)
        return {};
    const auto profile = QJsonDocument::fromJson(raw).object();
    const auto gpu = profile.value("gpu").toString();
    const auto architecture = profile.value("architecture").toInt();
    static const QRegularExpression uuid(QStringLiteral("\\AGPU-[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}\\z"));
    if (profile.value("schema") != "PGN_PRIVATE_LIGHT_WORKER_PROFILE_V1" ||
        (architecture != 75 && architecture != 86 && architecture != 89 && architecture != 120) || !uuid.match(gpu).hasMatch())
        return {};
    if (asked) *asked = architecture;
    return gpu;
}

inline QProcessEnvironment lightLaunchEnvironment(const QString& applicationRoot,
    const QString& genesis, const QString& lightState, bool isolatedTest,
    const QString& installedRoot = {})
{
    auto environment = QProcessEnvironment::systemEnvironment();
    if (isolatedTest && !environment.value("PGN_HORIZON_LIGHT_ORIGIN").isEmpty())
        return environment;

    for (const auto* key : {"PGN_HORIZON_LIGHT_ORIGIN", "PGN_HORIZON_LIGHT_PIN", "PGN_HORIZON_LIGHT_FALLBACKS",
                            "PGN_HORIZON_LIGHT_CA", "PGN_HORIZON_LIGHT_PROFILE",
                            "PGN_HORIZON_OWNED_WORK_DISCOVERY",
                            "PGN_HORIZON_VERIFIED_WORK_BOOTSTRAP",
                            "PGN_HORIZON_LIGHT_LOCAL_GPU", "PGN_HORIZON_LIGHT_LOCAL_ARCH",
                            "PGN_LIGHT_QUALIFICATION_WIZZ_DRIVER"})
        environment.remove(QString::fromLatin1(key));

    const QDir code(QDir(applicationRoot).filePath("EngineRuntime/light"));
    const auto path = code.filePath("gateway.json");
    const QFileInfo descriptor(path);
    QFile file(path);
    constexpr qint64 descriptorLimit = 4096;
    if (!descriptor.isFile() || descriptor.isSymLink() || descriptor.isJunction() ||
        !file.open(QIODevice::ReadOnly))
        return environment;

    const auto raw = file.read(descriptorLimit + 1);
    if (raw.size() > descriptorLimit)
        return environment;
    const auto pairing = QJsonDocument::fromJson(raw).object();
    const QRegularExpression hash(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    const QUrl origin(pairing.value("origin").toString(), QUrl::StrictMode);
    const auto pin = pairing.value("pin").toString();
    if (pairing.value("schema") != "PGN_HORIZON_LIGHT_GATEWAY_V1" ||
        pairing.value("genesis") != genesis || !hash.match(genesis).hasMatch() ||
        !validLightGateway(origin, pin))
        return environment;
    const auto standbyValue = pairing.value("fallbacks");
    if (!standbyValue.isUndefined() && !standbyValue.isArray())
        return environment;
    const auto standbys = standbyValue.toArray();
    if (standbys.size() > 3)
        return environment;
    for (const auto& value : standbys) {
        const auto standby = value.toObject();
        if (standby.size() != 2 || !validLightGateway(QUrl(standby.value("origin").toString(), QUrl::StrictMode),
                                                     standby.value("pin").toString()))
            return environment;
    }

    const QFileInfo certificate(code.filePath("gateway-ca.pem"));
    if (certificate.exists() || certificate.isSymLink()) {
        if (!certificate.isFile() || certificate.isSymLink() || certificate.isJunction() ||
            certificate.size() <= 0 || certificate.size() > 65536)
            return environment;
        QFile trustFile(certificate.absoluteFilePath());
        if (!trustFile.open(QIODevice::ReadOnly))
            return environment;
        const auto pem = trustFile.read(65537);
        if (pem.size() > 65536)
            return environment;
        const auto roots = QSslCertificate::fromData(pem);
        const auto now = QDateTime::currentDateTimeUtc();
        const bool current = std::ranges::any_of(roots, [&now](const auto& root) {
            return root.effectiveDate() <= now && now <= root.expiryDate();
        });
        if (!current) {
            // Keep an explicit profile's data and hardware settings when its
            // gateway certificate expires. The installed package supplies a
            // complete, chain-scoped configuration, including its own pin.
            if (!installedRoot.isEmpty() && QDir(installedRoot) != QDir(applicationRoot))
                return lightLaunchEnvironment(installedRoot, genesis, lightState, false);
            return environment;
        }
        environment.insert("PGN_HORIZON_LIGHT_CA", certificate.absoluteFilePath());
    }
    environment.insert("PGN_HORIZON_LIGHT_ORIGIN", origin.toString(QUrl::FullyEncoded));
    environment.insert("PGN_HORIZON_LIGHT_PIN", pin);
    if (!standbys.isEmpty())
        environment.insert("PGN_HORIZON_LIGHT_FALLBACKS",
                           QString::fromUtf8(QJsonDocument(standbys).toJson(QJsonDocument::Compact)));
    const QFileInfo profile(QDir(lightState).filePath("light-profile.json"));
    if (profile.isFile() && !profile.isSymLink() && !profile.isJunction())
        environment.insert("PGN_HORIZON_LIGHT_PROFILE", profile.absoluteFilePath());
    return environment;
}

// The key pin of a gateway this application runs on this computer, empty while its certificate is not usable.
[[nodiscard]] inline QString localGatewayPin(const QString& directory)
{
    const QDir root(directory);
    const QFileInfo file(root.filePath("gateway-cert.pem"));
    const QFileInfo privateKey(root.filePath("gateway-key.pem"));
    const auto validPem = [](const QFileInfo& pem) {
        return pem.isFile() && !pem.isSymLink() && !pem.isJunction() && pem.size() > 0 && pem.size() <= 65536;
    };
    if (!validPem(file) || !validPem(privateKey)) return {};
    const auto certificates = QSslCertificate::fromPath(file.absoluteFilePath());
    if (certificates.isEmpty()) return {};
    const auto& certificate = certificates.first();
    const auto now = QDateTime::currentDateTimeUtc();
    const auto key = certificate.publicKey();
    if (key.isNull() || certificate.effectiveDate() > now || certificate.expiryDate() < now
        || !certificate.subjectAlternativeNames().values(QSsl::IpAddressEntry).contains("127.0.0.1")) return {};
    return QString::fromLatin1(QCryptographicHash::hash(key.toDer(), QCryptographicHash::Sha256).toHex());
}

inline void useLocalGateway(QProcessEnvironment& environment, const QString& directory, int port, const QString& pin)
{
    environment.insert("PGN_HORIZON_LIGHT_ORIGIN", "https://127.0.0.1:" + QString::number(port));
    environment.insert("PGN_HORIZON_LIGHT_PIN", pin);
    environment.insert("PGN_HORIZON_LIGHT_CA", QFileInfo(QDir(directory).filePath("gateway-cert.pem")).absoluteFilePath());
    environment.remove("PGN_HORIZON_LIGHT_FALLBACKS");
}

// The port of the Light Miner's own gateway on this computer, 0 while no full node has answered it.
// The engine writes this file (light_local_gateway.py) once a full node found peer to peer has answered.
[[nodiscard]] inline int lightGatewayPort(const QString& directory, const QString& genesis)
{
    const QFileInfo descriptor(QDir(directory).filePath("light.json"));
    QFile file(descriptor.absoluteFilePath());
    if (!descriptor.isFile() || descriptor.isSymLink() || descriptor.isJunction() || descriptor.size() > 4096
        || genesis.isEmpty() || !file.open(QIODevice::ReadOnly)) return 0;
    const auto saved = QJsonDocument::fromJson(file.read(4096)).object();
    const auto port = saved.value("port").toInt();
    if (saved.value("schema") != "PGN_HORIZON_LIGHT_LOCAL_V1" || saved.value("genesis") != genesis) return 0;
    return port > 0 && port <= 65535 ? port : 0;
}

// Tasks 81 and 82: on an issuer-free chain a Light Miner asks full nodes it finds on the network, through its
// own gateway on this computer. False while none has answered: the environment then names no gateway at all,
// not even one that a package would name.
[[nodiscard]] inline bool preferLightGateway(QProcessEnvironment& environment, const QString& directory,
                                             const QString& genesis)
{
    const auto port = lightGatewayPort(directory, genesis);
    const auto pin = port ? localGatewayPin(directory) : QString{};
    if (pin.isEmpty()) {
        for (const char* name : {"PGN_HORIZON_LIGHT_ORIGIN", "PGN_HORIZON_LIGHT_PIN", "PGN_HORIZON_LIGHT_CA",
                                 "PGN_HORIZON_LIGHT_FALLBACKS"})
            environment.remove(name);
        return false;
    }
    useLocalGateway(environment, directory, port, pin);
    return true;
}

// True when the environment now names this node's own gateway, false when that gateway is not ready.
[[nodiscard]] inline bool preferOwnedGoldWork(QProcessEnvironment& environment, const QString& directory,
                                              const QString& genesis)
{
    const auto config = readGoldHostConfig(directory, genesis);
    const auto port = config.value("port").toInt();
    const bool peerListener = config.value("peer_listener") == true;
    if ((!peerListener && config.value("local_work") != true) || !config.value("early_audit").isObject()
        || (peerListener && config.value("public_authority").toString().isEmpty())
        || port < 1 || port > 65535 || !goldGatewayFeatureArguments(config)) return false;

    const auto localPin = localGatewayPin(directory);
    if (localPin.isEmpty()) return false;

    const QUrl origin(environment.value("PGN_HORIZON_LIGHT_ORIGIN"), QUrl::StrictMode);
    const auto pin = environment.value("PGN_HORIZON_LIGHT_PIN");
    if (!environment.contains("PGN_HORIZON_OWNED_WORK_DISCOVERY") && validLightGateway(origin, pin)) {
        const QJsonObject bootstrap{{"origin", origin.toString(QUrl::FullyEncoded)}, {"pin", pin},
                                    {"ca", environment.value("PGN_HORIZON_LIGHT_CA")},
                                    {"fallbacks", QJsonDocument::fromJson(environment.value("PGN_HORIZON_LIGHT_FALLBACKS").toUtf8()).array()}};
        environment.insert("PGN_HORIZON_VERIFIED_WORK_BOOTSTRAP", QString::fromUtf8(QJsonDocument(bootstrap).toJson(QJsonDocument::Compact)));
    }
    useLocalGateway(environment, directory, port, localPin);
    environment.insert("PGN_HORIZON_OWNED_WORK_DISCOVERY", "1");
    return true;
}

// An explicit profile may name a single node. Network views also read the nodes
// of the installed package, which belong to the same chain.
inline QJsonArray lightStatusFallbacks(const QProcessEnvironment& environment, const QString& genesis,
                                       const QString& installedRoot)
{
    const auto listed = [](const QProcessEnvironment& source) {
        return QJsonDocument::fromJson(source.value("PGN_HORIZON_LIGHT_FALLBACKS").toUtf8()).array();
    };
    auto result = listed(environment);
    if (installedRoot.isEmpty()) return result;
    const auto package = lightLaunchEnvironment(installedRoot, genesis, {}, false);
    // Package nodes under a private authority need that authority's certificate.
    if (package.value("PGN_HORIZON_LIGHT_CA") != environment.value("PGN_HORIZON_LIGHT_CA") &&
            !package.value("PGN_HORIZON_LIGHT_CA").isEmpty())
        return result;
    QStringList origins{environment.value("PGN_HORIZON_LIGHT_ORIGIN")};
    for (const auto& value : result) origins.append(value.toObject().value("origin").toString());
    auto nodes = listed(package);
    nodes.prepend(QJsonObject{{"origin", package.value("PGN_HORIZON_LIGHT_ORIGIN")},
                              {"pin", package.value("PGN_HORIZON_LIGHT_PIN")}});
    for (const auto& value : nodes) {
        const auto node = value.toObject();
        const auto origin = node.value("origin").toString();
        if (result.size() >= 3 || origins.contains(origin) ||
                !validLightGateway(QUrl(origin, QUrl::StrictMode), node.value("pin").toString()))
            continue;
        origins.append(origin);
        result.append(node);
    }
    return result;
}

} // namespace pgn::app
