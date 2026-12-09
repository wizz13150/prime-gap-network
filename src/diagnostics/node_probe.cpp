#include "diagnostics/node_probe.h"

#include "diagnostics/gateway_identity.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QHostInfo>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSslConfiguration>
#include <QSslKey>
#include <QTimeZone>
#include <QTimer>

#include <memory>

namespace pgn::diagnostics {
namespace {

constexpr qint64 answerLimit = 1024 * 1024;

QJsonObject certificateOf(const QSslCertificate& certificate)
{
    if (certificate.isNull()) return {};
    const auto now = QDateTime::currentDateTimeUtc();
    return {{"expires", certificate.expiryDate().toUTC().toString(Qt::ISODate)},
            {"days_left", now.daysTo(certificate.expiryDate())},
            {"valid_now", certificate.effectiveDate() <= now && now < certificate.expiryDate()}};
}

// Short machine codes only: nothing else a node writes is copied.
QString nodeError(const QByteArray& body)
{
    static const QRegularExpression code("\\A[a-z][a-z0-9_]{0,63}\\z");
    const auto error = QJsonDocument::fromJson(body).object().value("error").toString();
    return code.match(error).hasMatch() ? error : QString{};
}

// Is the server the configured node? Its pinned key, or for a public name a renewed key that a
// public authority vouches for. errorsIgnored: the handshake skipped trust errors for a pinned key.
GatewayIdentity probedIdentity(const QNetworkReply& reply, const Node& node, bool errorsIgnored)
{
    const auto session = reply.sslConfiguration();
    auto chain = session.peerCertificateChain();
    if (chain.isEmpty() && !session.peerCertificate().isNull()) chain = {session.peerCertificate()};
    return gatewayIdentity(chain, node.origin, node.pin, !errorsIgnored && node.authorities.isEmpty());
}

// A node's own self-signed certificate is recognised by its pinned key: its trust errors, and only
// those, are skipped. Anything else (expired, other host, other key) still fails.
void acceptPinnedSelfSigned(QNetworkReply* reply, const Node& node, const std::shared_ptr<bool>& ignored)
{
    QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply, pin = node.pin, ignored](const QList<QSslError>& errors) {
        if (!pinnedSelfSignedErrors(errors, reply->sslConfiguration().peerCertificate(), pin)) return;
        *ignored = true;
        reply->ignoreSslErrors(errors);
    });
}

} // namespace

struct NodeProbe::Run {
    QList<Node> nodes;
    QString genesis;
    MinerIdentity miner;
    Done done;
    int timeoutMs;
    QList<QJsonObject> results;
    QList<bool> finished;
    qsizetype remaining;
};

QString witnessScript(const QString& address)
{
    static const QString alphabet = QStringLiteral("qpzry9x8gf2tvdw0s3jn54khce6mua7l");
    const auto text = address.toLower();
    const auto separator = text.lastIndexOf('1');
    if (separator < 1 || text.size() - separator < 8 || text.size() > 90) return {};
    QList<int> values;
    for (const auto character : text.mid(separator + 1)) {
        const auto value = alphabet.indexOf(character);
        if (value < 0) return {};
        values.append(int(value));
    }
    values.resize(values.size() - 6);
    const int version = values.takeFirst();
    QByteArray program;
    int bits = 0, buffer = 0;
    for (const auto value : values) {
        buffer = ((buffer << 5) | value) & 0xfff;
        bits += 5;
        if (bits < 8) continue;
        bits -= 8;
        program.append(char((buffer >> bits) & 0xff));
    }
    if (version > 16 || program.size() < 2 || program.size() > 40) return {};
    QByteArray script;
    script.append(char(version ? 0x50 + version : 0));
    script.append(char(program.size()));
    return QString::fromLatin1((script + program).toHex());
}

QJsonArray ownReports(const QJsonObject& answer, const MinerIdentity& miner, qint64 nowMs)
{
    if (answer.value("schema") != "PGN_LIGHT_WORK_VIEW_V1") return {};
    const auto view = answer.value("view").toObject();
    QHash<QString, QJsonArray> audits;
    for (const auto& value : view.value("audits").toArray()) {
        const auto row = value.toObject();
        audits.insert(row.value("request_id").toString(), row.value("jobs").toArray());
    }
    QJsonArray result;
    for (const auto& value : view.value("state").toObject().value("leases").toArray()) {
        const auto lease = value.toObject();
        const auto request = lease.value("request").toString();
        const bool own = miner.requests.contains(request) ||
                         (!miner.script.isEmpty() && lease.value("miner_script").toString() == miner.script);
        if (!own || result.size() >= 24) continue;
        QJsonObject row{{"ticket", lease.value("ticket_number")}, {"network_state", lease.value("state")}};
        QJsonArray states;
        for (const auto& entry : audits.value(request)) {
            const auto job = entry.toObject();
            QJsonObject audit{{"state", job.value("state")}};
            if (job.value("expired").toBool()) audit.insert("expired", true);
            const auto deadline = job.value("deadline_time").toInteger();
            if (deadline > 0) audit.insert("deadline_in_min", (deadline * 1000 - nowMs) / 60000);
            states.append(audit);
        }
        row.insert("audits", states);
        result.append(row);
    }
    return result;
}

NodeProbe::NodeProbe(QObject* parent) : QObject(parent), network_(new QNetworkAccessManager(this)) {}

QNetworkRequest NodeProbe::request(const Node& node, const QString& path) const
{
    auto url = node.origin;
    url.setPath(path);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("Connection", "close");
    auto tls = QSslConfiguration::defaultConfiguration();
    tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
    // A fresh test each time, never a resumed session.
    tls.setSslOption(QSsl::SslOptionDisableSessionTickets, true);
    tls.setSslOption(QSsl::SslOptionDisableSessionSharing, true);
    if (!node.authorities.isEmpty()) tls.addCaCertificates(node.authorities);
    request.setSslConfiguration(tls);
    return request;
}

void NodeProbe::probe(const QList<Node>& nodes, const QString& genesis, const MinerIdentity& miner, Done done, int timeoutMs)
{
    auto run = std::make_shared<Run>(Run{nodes, genesis, miner, std::move(done), timeoutMs, {}, {}, nodes.size()});
    if (nodes.isEmpty()) {
        QTimer::singleShot(0, this, [run] { run->done({}); });
        return;
    }
    for (qsizetype index = 0; index < nodes.size(); ++index) {
        const auto& node = nodes[index];
        run->finished.append(false);
        run->results.append(QJsonObject{{"node", node.name}, {"host", node.origin.host()}, {"port", node.origin.port(443)},
                                        {"ok", false}, {"tested", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}});
    }
    for (qsizetype index = 0; index < nodes.size(); ++index) {
        // No step of a probe may keep the export waiting.
        QTimer::singleShot(timeoutMs + 2000, this, [this, run, index] {
            if (run->finished[index]) return;
            auto& result = run->results[index];
            if (!result.contains("error") && !result.value("ok").toBool()) result.insert("error", "no answer in time");
            complete(run, index);
        });
        QElapsedTimer lookup;
        lookup.start();
        QHostInfo::lookupHost(nodes[index].origin.host(), this, [this, run, index, lookup](const QHostInfo& host) {
            if (run->finished[index]) return;
            auto& result = run->results[index];
            result.insert("dns_ms", lookup.elapsed());
            result.insert("dns_addresses", qint64(host.addresses().size()));
            if (host.error() == QHostInfo::NoError) {
                status(run, index);
                return;
            }
            result.insert("error", "name not found: " + host.errorString());
            complete(run, index);
        });
    }
}

void NodeProbe::complete(const std::shared_ptr<Run>& run, qsizetype index)
{
    if (std::exchange(run->finished[index], true) || --run->remaining > 0) return;
    QJsonArray results;
    for (const auto& result : run->results) results.append(result);
    run->done(results);
}

void NodeProbe::status(const std::shared_ptr<Run>& run, qsizetype index)
{
    const auto node = run->nodes[index];
    auto request = this->request(node, "/v1/status");
    request.setTransferTimeout(run->timeoutMs);
    const auto startedUtc = QDateTime::currentMSecsSinceEpoch();
    QElapsedTimer elapsed;
    elapsed.start();
    auto* reply = network_->get(request);
    const auto ignored = std::make_shared<bool>(false);
    connect(reply, &QNetworkReply::sslErrors, reply, [run, index, reply, pin = node.pin](const QList<QSslError>& errors) {
        run->results[index].insert("certificate", certificateOf(reply->sslConfiguration().peerCertificate()));
        QJsonArray reasons;
        for (const auto& error : errors.first(qMin<qsizetype>(errors.size(), 4))) reasons.append(error.errorString());
        // The node's own self-signed certificate, recognised by its pinned key, is not a refusal:
        // acceptPinnedSelfSigned skips exactly these errors. They stay in the report, apart from the
        // refusals (NET-02 said "not accepted" for this computer's own node on Windows, 9 Dec).
        const bool pinned = pinnedSelfSignedErrors(errors, reply->sslConfiguration().peerCertificate(), pin);
        run->results[index].insert(pinned ? "certificate_pinned_trust_errors" : "certificate_errors", reasons);
    });
    acceptPinnedSelfSigned(reply, node, ignored);
    connect(reply, &QNetworkReply::encrypted, reply, [run, index, reply, node, ignored] {
        const auto certificate = reply->sslConfiguration().peerCertificate();
        run->results[index].insert("certificate", certificateOf(certificate));
        if (node.pin.isEmpty()) return;
        const auto identity = probedIdentity(*reply, node, *ignored);
        const bool same = identity == GatewayIdentity::Pinned || identity == GatewayIdentity::PublicAuthority;
        run->results[index].insert("identity_matches", same);
        if (identity == GatewayIdentity::PublicAuthority) {
            run->results[index].insert("identity", "renewed key, public authority");
            noteGatewayKeyChanged(node.origin);
        }
        // Nothing is sent to a server that is not the configured node.
        if (!same) reply->abort();
    });
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64) {
        if (received > answerLimit) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, run, index, reply, elapsed, startedUtc] {
        reply->deleteLater();
        if (run->finished[index]) return;
        auto& result = run->results[index];
        result.insert("latency_ms", elapsed.elapsed());
        const auto http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto body = reply->read(answerLimit);
        if (http) {
            result.insert("http_status", http);
            const auto date = QDateTime::fromString(QString::fromLatin1(reply->rawHeader("Date")).replace("GMT", "+0000"), Qt::RFC2822Date);
            // The header has whole seconds; compare with the middle of the request.
            if (date.isValid()) result.insert("node_clock_ahead_s",
                qRound(double(date.toMSecsSinceEpoch() + 500 - startedUtc - elapsed.elapsed() / 2) / 1000));
            const auto reason = nodeError(body);
            if (!reason.isEmpty()) result.insert("node_error", reason);
        }
        if (reply->error() != QNetworkReply::NoError && !http) {
            result.insert("error", result.value("identity_matches") == QJsonValue(false)
                                       ? QStringLiteral("the server is not the configured node (different key)")
                                       : reply->errorString());
            complete(run, index);
            return;
        }
        const auto answer = QJsonDocument::fromJson(body).object();
        if (http != 200 || answer.value("schema") != "PGN_LIGHT_STATUS_V1") {
            result.insert("error", http == 200 ? QStringLiteral("unexpected answer") : QStringLiteral("HTTP %1").arg(http));
            complete(run, index);
            return;
        }
        result.insert("ok", true);
        result.insert("same_network", answer.value("genesis").toString() == run->genesis);
        result.insert("height", answer.value("head_height"));
        result.insert("head", answer.value("head_hash").toString().left(10));
        for (const auto* key : {"ready", "work_issuer_ready"})
            if (answer.value(key).isBool()) result.insert(key, answer.value(key));
        if (answer.value("work_issuer").isString()) result.insert("work_issuer", answer.value("work_issuer").toString().left(12));
        const auto epoch = answer.value("work_epoch").toObject();
        if (!epoch.isEmpty()) {
            QJsonArray issuers;
            for (const auto& issuer : epoch.value("issuers").toArray()) issuers.append(issuer.toString().left(12));
            result.insert("work_epoch", QJsonObject{{"identity", epoch.value("identity").toString().left(10)},
                                                    {"width", epoch.value("width")}, {"issuers", issuers}});
        }
        const auto head = answer.value("head_hash").toString();
        if (answer.value("ready").toBool() && head.size() == 64 && !run->miner.isEmpty()) reports(run, index, head);
        else complete(run, index);
    });
}

void NodeProbe::reports(const std::shared_ptr<Run>& run, qsizetype index, const QString& head)
{
    const auto node = run->nodes[index];
    auto request = this->request(node, "/v1/work-view");
    request.setTransferTimeout(run->timeoutMs);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    const QJsonObject page{{"head_hash", head}, {"kind", "tickets"}, {"offset", 0}, {"limit", 100}};
    auto* reply = network_->post(request, QJsonDocument(page).toJson(QJsonDocument::Compact));
    const auto ignored = std::make_shared<bool>(false);
    acceptPinnedSelfSigned(reply, node, ignored);
    connect(reply, &QNetworkReply::encrypted, reply, [reply, node, ignored] {
        if (node.pin.isEmpty()) return;
        const auto identity = probedIdentity(*reply, node, *ignored);
        if (identity != GatewayIdentity::Pinned && identity != GatewayIdentity::PublicAuthority) reply->abort();
    });
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64) {
        if (received > answerLimit) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, run, index, reply] {
        reply->deleteLater();
        if (run->finished[index]) return;
        auto& result = run->results[index];
        const auto http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto body = reply->read(answerLimit);
        if (http == 200) result.insert("own_reports", ownReports(QJsonDocument::fromJson(body).object(), run->miner,
                                                                  QDateTime::currentMSecsSinceEpoch()));
        else {
            const auto reason = nodeError(body);
            result.insert("own_reports_error", http ? QStringLiteral("HTTP %1 %2").arg(http).arg(reason).trimmed()
                                                    : reply->errorString());
        }
        complete(run, index);
    });
}

} // namespace pgn::diagnostics
