#pragma once

// How a configured gateway proves who it is over TLS.
//
// Its pinned public key, as always. A gateway at a public DNS name may also prove a renewed
// key with a certificate that a public authority vouches for: the whole chain, its dates and
// the exact host name, against this computer's own authorities. Tailscale renews the public
// gateways' certificates about a month before they expire, sometimes with a new key; the
// miners must not lose the gateway until the next release. IP and localhost gateways, which
// use their own self-signed certificates, keep the pin as their only proof.
//
// The light miner applies the same rule (src/engine/gold/light_work_client.py).

#include <QByteArray>
#include <QCryptographicHash>
#include <QDebug>
#include <QHostAddress>
#include <QList>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QSsl>
#include <QSslCertificate>
#include <QSslError>
#include <QSslKey>
#include <QSslSocket>
#include <QString>
#include <QUrl>

#include <functional>

namespace pgn::diagnostics {

inline constexpr const char* GatewayKeyChangedMessage = "Gateway certificate key changed; accepted by its public authority";

enum class GatewayIdentity { Unknown, Differs, Pinned, PublicAuthority };

inline QByteArray certificateKeyPin(const QSslCertificate& certificate)
{
    const auto key = certificate.publicKey();
    if (key.isNull()) return {};
    return QCryptographicHash::hash(key.toDer(), QCryptographicHash::Sha256).toHex();
}

// Only a public DNS name can carry a certificate from a public authority.
inline bool publicGatewayHost(const QString& host)
{
    auto name = host.toLower();
    while (name.endsWith('.')) name.chop(1);
    if (name.isEmpty() || name.size() > 253) return false;
    QString bare = name;
    if (bare.startsWith('[') && bare.endsWith(']')) bare = bare.mid(1, bare.size() - 2);
    if (!QHostAddress(bare).isNull()) return false;
    if (name == "localhost") return false;
    for (const auto* suffix : {".localhost", ".local", ".localdomain", ".internal", ".lan", ".home.arpa"})
        if (name.endsWith(QLatin1String(suffix))) return false;
    static const QRegularExpression label(QStringLiteral("\\A[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\\z"));
    const auto labels = name.split('.');
    if (labels.size() < 2) return false;
    for (const auto& part : labels)
        if (!label.match(part).hasMatch()) return false;
    bool numeric = false;
    labels.last().toLongLong(&numeric);
    return !numeric;
}

// Errors only about trusting the issuer. A pinned self-signed gateway raises these and nothing else.
inline bool pinnedSelfSignedErrors(const QList<QSslError>& errors, const QSslCertificate& peer, const QByteArray& pin)
{
    if (pin.isEmpty() || errors.isEmpty() || certificateKeyPin(peer) != pin) return false;
    for (const auto& error : errors) {
        switch (error.error()) {
        case QSslError::SelfSignedCertificate:
        case QSslError::SelfSignedCertificateInChain:
        case QSslError::CertificateUntrusted:
        case QSslError::UnableToGetLocalIssuerCertificate:
        case QSslError::UnableToVerifyFirstCertificate:
            continue;
        default:
            return false;
        }
    }
    return true;
}

using CertificateVerifier = std::function<QList<QSslError>(const QList<QSslCertificate>&, const QString&)>;

// Verify a chain against this computer's authorities alone, with its dates and host name.
// A TLS backend that cannot verify certificates refuses.
inline QList<QSslError> publicAuthorityErrors(const QList<QSslCertificate>& chain, const QString& host)
{
    if (chain.isEmpty() || host.isEmpty() ||
        !QSslSocket::isFeatureSupported(QSsl::SupportedFeature::CertificateVerification))
        return {QSslError(QSslError::UnspecifiedError)};
    return QSslCertificate::verify(chain, host);
}

// chain: the peer's certificates, leaf first.
// handshakeVerifiedPublicly: the TLS handshake succeeded in VerifyPeer mode, with no error
// ignored and only the system's authorities configured; it already checked the chain, the
// dates and the host name.
inline GatewayIdentity gatewayIdentity(const QList<QSslCertificate>& chain, const QUrl& origin, const QByteArray& pin,
                                       bool handshakeVerifiedPublicly,
                                       const CertificateVerifier& verify = publicAuthorityErrors)
{
    if (chain.isEmpty()) return GatewayIdentity::Unknown;
    const auto key = certificateKeyPin(chain.first());
    if (key.isEmpty()) return GatewayIdentity::Unknown;
    if (key == pin) return GatewayIdentity::Pinned;
    if (!publicGatewayHost(origin.host())) return GatewayIdentity::Differs;
    if (handshakeVerifiedPublicly) return GatewayIdentity::PublicAuthority;
    return verify(chain, origin.host()).isEmpty() ? GatewayIdentity::PublicAuthority : GatewayIdentity::Differs;
}

// One line per origin and process. True the first time.
inline bool noteGatewayKeyChanged(const QUrl& origin)
{
    static QMutex mutex;
    static QSet<QString> noted;
    const auto where = origin.host().toLower() + ':' + QString::number(origin.port(443));
    {
        const QMutexLocker lock(&mutex);
        if (noted.contains(where)) return false;
        noted.insert(where);
    }
    qWarning().noquote() << QString::fromLatin1(GatewayKeyChangedMessage) + " (" + where + ")";
    return true;
}

} // namespace pgn::diagnostics
