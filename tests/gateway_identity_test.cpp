// How Horizon recognises a configured gateway over TLS (task TL, 7 December 2026).
//
// Its pinned key as before; at a public DNS name, also a renewed key that a public authority
// vouches for; never for IP or localhost gateways. A node's own self-signed certificate is
// recognised by its pinned key in the diagnostic probe (CO review: 44 failures out of 46).

#include "diagnostics/gateway_identity.h"

#include <QCoreApplication>
#include <QSslCertificate>
#include <QSslError>
#include <QUrl>

#include <cstdio>

using namespace pgn::diagnostics;

namespace {

int failures = 0;

void expect(bool condition, const char* what)
{
    if (condition) return;
    ++failures;
    std::fprintf(stderr, "FAILED: %s\n", what);
}

// A self-signed test certificate for gateway.pgn-ci.net and 127.0.0.1. Its key was discarded.
constexpr char TestCertificate[] = R"(-----BEGIN CERTIFICATE-----
MIIBhDCCASqgAwIBAgIUJFuXYEGnjJBML3ZFaG0ojX0Wf1YwCgYIKoZIzj0EAwIw
HTEbMBkGA1UEAwwSZ2F0ZXdheS5wZ24tY2kubmV0MCAXDTI2MTIwNzIwMTI1OVoY
DzIxMjYxMTEzMjAxMjU5WjAdMRswGQYDVQQDDBJnYXRld2F5LnBnbi1jaS5uZXQw
WTATBgcqhkjOPQIBBggqhkjOPQMBBwNCAARR5qYQPi8iGK9KOu/VJ2/C6PBPsAGY
mxRCLsUcG+V8QYyeyrKSkbjbuDMtDIrmDJWYmftLkXDvFAEnGbu3gTK7o0YwRDAj
BgNVHREEHDAaghJnYXRld2F5LnBnbi1jaS5uZXSHBH8AAAEwHQYDVR0OBBYEFNC4
zqaSB4XHAV9xaA8YXLWNJRKoMAoGCCqGSM49BAMCA0gAMEUCIAx4w/pNW0drGVj/
3roEnFUxu6cO5DM8mcaG7742S3BEAiEA83L6PbVHpBs8CxYZJGkCUFRPhbuvoktb
FaC+DHePdQc=
-----END CERTIFICATE-----
)";
// The same SPKI hash as the light miner's certificate_key_pin() of this certificate.
constexpr char TestPin[] = "f52bf45cd75632715c90d01240526dfe3423991f8a4b712bf9ee589eed310fca";
const QByteArray OtherPin(64, '0');

QList<QSslError> refuse(const QList<QSslCertificate>&, const QString&) { return {QSslError(QSslError::CertificateUntrusted)}; }
QList<QSslError> vouch(const QList<QSslCertificate>&, const QString&) { return {}; }

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const auto certificates = QSslCertificate::fromData(TestCertificate, QSsl::Pem);
    expect(certificates.size() == 1, "the test certificate parses");
    if (certificates.size() != 1) return 1;
    const auto& certificate = certificates.first();
    const QList<QSslCertificate> chain{certificate};
    const QUrl publicGateway("https://gateway.pgn-ci.net:8443");

    expect(certificateKeyPin(certificate) == TestPin, "the pin is the SHA-256 of the SPKI, as in the light miner");

    for (const auto* host : {"wizz.tail6acec6.ts.net", "alex.tail6acec6.ts.net", "gateway.pgn-ci.net", "WIZZ.tail6acec6.ts.net."})
        expect(publicGatewayHost(QString::fromLatin1(host)), host);
    for (const auto* host : {"127.0.0.1", "::1", "[::1]", "100.101.102.103", "localhost", "LOCALHOST", "node.localhost",
                             "gateway", "wizz.local", "box.internal", "printer.lan", "a.home.arpa", "1.2.3", "",
                             "bad_name.example.net"})
        expect(!publicGatewayHost(QString::fromLatin1(host)), host);

    // The pinned key, at any host, exactly as before.
    for (const auto* origin : {"https://gateway.pgn-ci.net:8443", "https://127.0.0.1:30330", "https://localhost:30330"})
        expect(gatewayIdentity(chain, QUrl(origin), TestPin, false, refuse) == GatewayIdentity::Pinned, origin);
    expect(gatewayIdentity({}, publicGateway, TestPin, true, vouch) == GatewayIdentity::Unknown, "no certificate, no identity");

    // A renewed key at a public name: the handshake's own public verification, or a verification of the chain.
    expect(gatewayIdentity(chain, publicGateway, OtherPin, true, refuse) == GatewayIdentity::PublicAuthority,
           "a publicly verified handshake vouches for a renewed key");
    expect(gatewayIdentity(chain, publicGateway, OtherPin, false, vouch) == GatewayIdentity::PublicAuthority,
           "a public authority vouches for a renewed key");
    expect(gatewayIdentity(chain, publicGateway, OtherPin, false, refuse) == GatewayIdentity::Differs,
           "without a public authority a renewed key is refused");
    // A self-signed certificate is not vouched for by this computer's authorities.
    expect(gatewayIdentity(chain, publicGateway, OtherPin, false) == GatewayIdentity::Differs,
           "the system's authorities do not vouch for a self-signed certificate");

    // IP and localhost gateways stay pin-only, whatever any authority says.
    for (const auto* origin : {"https://127.0.0.1:30330", "https://localhost:30330", "https://[::1]:30330", "https://gateway:8443"})
        expect(gatewayIdentity(chain, QUrl(origin), OtherPin, true, vouch) == GatewayIdentity::Differs, origin);

    // The probe skips only issuer-trust errors, and only for the pinned key.
    const QList<QSslError> selfSigned{QSslError(QSslError::SelfSignedCertificate, certificate),
                                      QSslError(QSslError::CertificateUntrusted, certificate)};
    expect(pinnedSelfSignedErrors(selfSigned, certificate, TestPin), "a pinned self-signed node is recognised");
    for (const auto error : {QSslError::SelfSignedCertificateInChain, QSslError::UnableToGetLocalIssuerCertificate,
                             QSslError::UnableToVerifyFirstCertificate})
        expect(pinnedSelfSignedErrors({QSslError(error, certificate)}, certificate, TestPin), "an issuer-trust error is skipped");
    expect(!pinnedSelfSignedErrors(selfSigned, certificate, OtherPin), "another key still fails");
    expect(!pinnedSelfSignedErrors(selfSigned, certificate, {}), "a node without a pin still fails");
    expect(!pinnedSelfSignedErrors({}, certificate, TestPin), "nothing to skip");
    for (const auto error : {QSslError::HostNameMismatch, QSslError::CertificateExpired, QSslError::CertificateNotYetValid,
                             QSslError::CertificateRevoked, QSslError::InvalidPurpose, QSslError::CertificateSignatureFailed})
        expect(!pinnedSelfSignedErrors(selfSigned + QList<QSslError>{QSslError(error, certificate)}, certificate, TestPin),
               "any other error still fails");

    // One line per origin.
    expect(noteGatewayKeyChanged(QUrl("https://wizz.tail6acec6.ts.net:8443")), "the first change is written");
    expect(!noteGatewayKeyChanged(QUrl("https://WIZZ.tail6acec6.ts.net:8443")), "the same origin is written once");
    expect(noteGatewayKeyChanged(QUrl("https://alex.tail6acec6.ts.net:8443")), "another origin is written too");

    if (failures) return 1;
    std::puts("gateway identity: all checks passed");
    return 0;
}
