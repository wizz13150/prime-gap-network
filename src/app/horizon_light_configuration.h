#pragma once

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

inline QString lightProfileGpu(const QProcessEnvironment& environment)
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
        (architecture != 86 && architecture != 120) || !uuid.match(gpu).hasMatch())
        return {};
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

} // namespace pgn::app
