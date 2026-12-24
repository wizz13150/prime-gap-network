#pragma once

#include "app/horizon_light_configuration.h"
#include "diagnostics/gateway_identity.h"
#include "ui/gateway_exchange_window.h"
#include "wallet/ticket_atlas_snapshot.h"
#include "wallet/network_metrics_snapshot.h"
#include "wallet/public_work_merge.h"
#include "wallet/public_work_snapshot.h"
#include "wallet/audit_activity_snapshot.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSslConfiguration>
#include <QSslKey>
#include <QTimer>
#include <QPointer>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace pgn::app {

class HorizonLightStatus final : public QObject
{
public:
    HorizonLightStatus(QObject* parent, const QString& genesis, QUrl origin, QByteArray pin,
                       const QList<QSslCertificate>& extraAuthorities = {}, bool monitorHead = true,
                       const QJsonArray& fallbacks = {})
        : QObject(parent), m_genesis(genesis.toLower()), m_monitorHead(monitorHead)
    {
        configure(std::move(origin), std::move(pin), extraAuthorities, fallbacks);
    }

    bool configured() const { return !m_request.url().isEmpty(); }

    // Names the gateway once. An issuer-free full node provisions its own gateway after Horizon
    // starts (plan 81), so its status learns the address then, never twice.
    bool configure(QUrl origin, QByteArray pin, const QList<QSslCertificate>& extraAuthorities = {},
                   const QJsonArray& fallbacks = {})
    {
        if (configured()) return false;
        const QRegularExpression hash(QStringLiteral("\\A[0-9a-f]{64}\\z"));
        if (!hash.match(m_genesis).hasMatch() || !validLightGateway(origin, QString::fromLatin1(pin)) ||
            fallbacks.size() > 3) {
            return false;
        }
        QList<Endpoint> endpoints{{origin, std::move(pin)}};
        for (const auto& value : fallbacks) {
            const auto descriptor = value.toObject();
            const QUrl other(descriptor.value("origin").toString(), QUrl::StrictMode);
            const auto otherPin = descriptor.value("pin").toString();
            if (!validLightGateway(other, otherPin)) return false;
            endpoints.append({other, otherPin.toLatin1()});
        }
        m_endpoints = std::move(endpoints);
        origin.setPath(QStringLiteral("/v1/status"));
        m_request = QNetworkRequest(origin);
        m_request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        m_request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
        m_request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
        m_request.setRawHeader("Accept", "application/json");
        // A UI read is admitted only with the certificate of its own TLS connection.
        m_request.setRawHeader("Connection", "close");
        auto tls = QSslConfiguration::defaultConfiguration();
        tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
        tls.setSslOption(QSsl::SslOptionDisableSessionTickets, true);
        tls.setSslOption(QSsl::SslOptionDisableSessionSharing, true);
        // Preserve the system trust store when no extra CA certificates are configured.
        if (!extraAuthorities.isEmpty()) tls.addCaCertificates(extraAuthorities);
        m_privateAuthorities = !extraAuthorities.isEmpty();
        m_request.setSslConfiguration(tls);
        m_issue.clear();
        if (!m_monitorHead) return true;
        auto* refresh = new QTimer(this);
        // Alex 20 Dec 2026: at start the own gateway needs ~20 s; until its first verified
        // head the table showed the Core's stale rows for 30 s or more. Ask every 2 s until
        // the head is verified, then every 20 s.
        refresh->setInterval(2000);
        m_headTimer = refresh;
        refresh->setTimerType(Qt::CoarseTimer);
        connect(refresh, &QTimer::timeout, this, [this] { refreshHead(); });
        refresh->start();
        QTimer::singleShot(0, this, [this] { refreshHead(); });
        return true;
    }

    qint64 height() const { return m_height; }
    bool ready() const { return m_issue.isEmpty() && m_ready; }
    QPointer<QTimer> m_headTimer;
    QString verifiedTip() const { return ready() ? m_tip : QString{}; }
    QString issue() const { return m_issue; }
    // Why the last work page of a node was not used, for the diagnostics. Empty after a usable page.
    QString workFailure() const { return m_workFailure; }
    void observeNativeHead(qint64 height, const QString& hash)
    {
        if (m_request.url().isEmpty()) return;
        m_height = height;
        m_tip = hash;
        m_ready = height >= 0 && !hash.isEmpty();
    }
    std::function<void(qint64,const QString&)> onHead;
    std::function<void(const QJsonObject&)> onMetrics;
    // Every exchange with a node: the wait until its answer, or that it was refused or cut off.
    std::function<void(const ui::GatewayExchange&)> onExchange;
    // Beta 136: the word of the network index, carried by /v1/status ({"state", "reason", "coverage"}).
    std::function<void(QJsonObject)> onNetworkSummary;

    // The network index of the full node this Horizon reads (Beta 136, /v1/network-index): its "index" object,
    // {"unsupported": true} from an older full node that does not know the route, or {} when nothing usable came back.
    void readNetworkIndex(std::function<void(QJsonObject)> consume)
    {
        if (m_request.url().isEmpty()) {
            consume({});
            return;
        }
        auto request = m_request;
        auto url = request.url();
        url.setPath(QStringLiteral("/v1/network-index"));
        request.setUrl(url);
        read(request, MaxNetworkIndexBytes, [this, consume = std::move(consume)](QNetworkReply& reply, bool pinned) {
            const auto status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (pinned && status == 404) {
                consume(QJsonObject{{"unsupported", true}});
                return;
            }
            if (!pinned || !validResponse(reply, MaxNetworkIndexBytes)) {
                consume({});
                return;
            }
            const auto result = QJsonDocument::fromJson(reply.readAll()).object();
            const auto index = result.value("index").toObject();
            const auto state = index.value("state").toString();
            if (result.value("schema") != QStringLiteral("PGN_LIGHT_NETWORK_INDEX_V1") || result.value("genesis") != m_genesis ||
                index.value("schema") != QStringLiteral("PGN_NETWORK_INDEX_V1") ||
                !QStringList{"fluid", "busy", "saturated", "unknown"}.contains(state)) {
                consume({});
                return;
            }
            consume(index);
        });
    }

    void readAuditBacklog(qint64 height, const QString& head, std::function<void(QJsonObject)> consume)
    {
        if (m_request.url().isEmpty()) {
            consume({});
            return;
        }
        if (m_backlogHead == head && m_backlogAge.isValid() && m_backlogAge.elapsed() < 10000) {
            consume(m_backlogTotal);
            return;
        }
        m_backlogConsumers.append({head, std::move(consume)});
        if (m_backlogConsumers.size() > 1) return; // Answered by the read in progress.
        auto request = m_request;
        auto url = request.url();
        url.setPath(QStringLiteral("/v1/audit-backlog"));
        request.setUrl(url);
        struct Answers { QList<QJsonObject> nodes; qsizetype waiting; };
        auto answers = std::make_shared<Answers>(Answers{{}, m_endpoints.size()});
        for (qsizetype index = 0; index < m_endpoints.size(); ++index) {
            readAt(request, MaxStatusBytes, [this, height, head, answers](QNetworkReply& reply, bool pinned) {
                if (pinned && validResponse(reply, MaxStatusBytes)) {
                    const auto result = QJsonDocument::fromJson(reply.readAll()).object();
                    if (result.value("schema") == "PGN_LIGHT_AUDIT_BACKLOG_V1" &&
                        result.value("genesis") == m_genesis && result.value("ready") == true &&
                        result.value("head_height").toInteger(-1) == height &&
                        result.value("head_hash") == head && result.value("backlog").isObject())
                        answers->nodes.append(result.value("backlog").toObject());
                }
                if (--answers->waiting > 0) return;
                m_backlogHead = head;
                m_backlogTotal = wallet::sumAuditBacklogs(answers->nodes);
                if (m_backlogTotal.isEmpty()) m_backlogAge.invalidate();
                else m_backlogAge.start();
                const auto consumers = std::exchange(m_backlogConsumers, {});
                for (const auto& [asked, answer] : consumers) answer(asked == head ? m_backlogTotal : QJsonObject{});
            }, {}, {index}, 0);
        }
    }

    // This node's own tickets in a block whose audit opening is not made yet (open_audits_pending of its own
    // gateway); -1 when there is no answer, -2 when the gateway answered that it is not at the head yet (a node
    // still syncing has no opening it can send). Horizon closes only at 0 (14 Dec 2026, blocks 201 and 296).
    void readOpenAuditsPending(std::function<void(int)> consume)
    {
        if (m_request.url().isEmpty() || m_endpoints.isEmpty()) { consume(-1); return; }
        // A peer (including a second local instance on a different port)
        // cannot vouch for the openings of this miner.
        readAt(m_request, MaxOpenStatusBytes, [this, consume = std::move(consume)](QNetworkReply& reply, bool pinned) {
            if (!pinned || !validResponse(reply, MaxOpenStatusBytes)) { consume(-1); return; }
            const auto body = reply.readAll();
            const auto head = parseStatus(body);
            const int count = QJsonDocument::fromJson(body).object().value(QStringLiteral("open_audits_pending")).toInt(-1);
            if (head && !head->ready) { consume(-2); return; }
            consume(head && count >= 0 ? count : -1);
        }, {}, {0}, 0);
    }

    void readTicketAtlas(std::function<void(QJsonObject, QString)> consume)
    {
        readTicketAtlas({}, {}, 256, std::move(consume));
    }

    void readTicketAtlas(const QString& start, const QString& end, int bins,
                         std::function<void(QJsonObject, QString)> consume)
    {
        if (m_request.url().isEmpty()) {
            consume({}, QStringLiteral("The Horizon C3 gateway is not configured"));
            return;
        }
        const bool scoped = !start.isEmpty() || !end.isEmpty() || bins != 256;
        if (scoped && !ready()) {
            consume({}, QStringLiteral("Waiting for the verified network head"));
            return;
        }
        const auto tip = m_tip;
        const auto height = m_height;
        QByteArray body;
        auto request = m_request;
        auto url = request.url();
        url.setPath(scoped ? QStringLiteral("/v1/ticket-atlas-scope") : QStringLiteral("/v1/ticket-atlas"));
        if (scoped) {
            request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            const QJsonObject scope{{"head_hash", tip}, {"start", start}, {"end", end}, {"bins", bins}};
            body = QJsonDocument(scope).toJson(QJsonDocument::Compact);
        }
        request.setUrl(url);
        read(request, MaxAtlasBytes, [this, scoped, tip, height, start, end, bins,
                                    consume = std::move(consume)](QNetworkReply& reply, bool pinned) {
            if (!validResponse(reply, MaxAtlasBytes)) {
                consume({}, QStringLiteral("The Horizon C3 ticket atlas is unavailable"));
                return;
            }
            if (!pinned) {
                consume({}, QStringLiteral("The Horizon C3 gateway identity does not match"));
                return;
            }
            const auto result = QJsonDocument::fromJson(reply.readAll()).object();
            const auto atlas = result.value("atlas").toObject();
            if (result.value("schema") != QStringLiteral("PGN_LIGHT_TICKET_ATLAS_V1") ||
                result.value("genesis") != m_genesis || result.value("ready") != QJsonValue(true) ||
                result.value("head_height") != atlas.value("height") ||
                result.value("head_hash") != atlas.value("bestblockhash") ||
                (scoped && (tip != m_tip || height != m_height || result.value("head_hash") != tip ||
                            result.value("head_height").toInteger(-1) != height))) {
                consume({}, QStringLiteral("The Horizon C3 gateway did not return an anchored ticket atlas"));
                return;
            }
            const auto error = wallet::validateTicketAtlas(atlas, m_genesis, start, end, bins);
            consume(error.isEmpty() ? atlas : QJsonObject{}, error);
        }, body);
    }

    void readTicketSeries(int offset, int limit, std::function<void(QJsonObject, QString)> done)
    {
        if (!ready() || m_tip.isEmpty()) {
            done({}, QStringLiteral("Waiting for the verified network head"));
            return;
        }
        // Block counts belong to the chain. Never merge counts across nodes.
        readWorkPage(requestOrder(), QStringLiteral("ticket_series"), offset, limit, {}, std::move(done));
    }

    void readWorkView(const QString& kind, int offset, int limit, const QString& id,
                      std::function<void(QJsonObject, QString)> consume, bool newestOnly = false)
    {
        if (!ready() || m_tip.isEmpty()) {
            consume({}, QStringLiteral("Waiting for the verified network head"));
            return;
        }
        // An exact ticket stops at the first node that holds it. A table page shows
        // the unsettled reports of every reachable node. One node goes the same way: its own
        // list holds a reservation and its signed report as two rows (Alex, 20 Dec 2026).
        if (!id.isEmpty()) {
            readWorkPage(requestOrder(), kind, offset, limit, id, [consume = std::move(consume)](QJsonObject view, QString error) {
                if (error.isEmpty()) consume(workSnapshot(view), {});
                else consume({}, error);
            });
            return;
        }
        auto merge = std::make_shared<WorkMerge>();
        merge->kind = kind;
        merge->newestOnly = newestOnly && kind == "tickets" && offset == 0 && limit == WorkPageRows;
        merge->tip = m_tip;
        merge->offset = offset;
        merge->limit = limit;
        merge->order = requestOrder();
        merge->sources.resize(merge->order.size());
        merge->usable = QList<bool>(merge->order.size(), false);
        merge->waiting = merge->order.size();
        merge->consume = std::move(consume);
        for (qsizetype source = 0; source < merge->order.size(); ++source) collectWork(merge, source);
    }

    // The longest a page of the whole list may take while its bytes keep coming; a silence is cut long before.
    qint64 workTransferMs = 60000;

    // The whole list of the tickets in progress, merged, in one reading: each node gives its own list once, from its first
    // page to its first settled ticket. A node whose first page has not moved is asked nothing more, except once a minute,
    // because an audit of an older ticket changes neither that page nor its revision.
    //   held: the "list" number of the answer the caller still shows, 0 for none or for a list from elsewhere. {"same": true}
    //         answers only for that very list, when nothing moved.
    //   heard: called each time something of a page comes in; false ends the reading there, and the caller gets no answer.
    // The answer also says "list" (its number), "requests" (the most asked of one node), "nodes" (who answered), "asked" and
    // "absent" (how many nodes were asked, how many gave no list) and "missing" (why a node that answered did not give all of
    // its tickets; not there when it did). With an error, "answered" says that a node did answer, but not with a usable list,
    // and "slow" that a page was still coming in when its time ran out.
    void readWorkList(int most, qint64 held, std::function<bool()> heard, std::function<void(QJsonObject, QString)> consume)
    {
        if (!ready() || m_tip.isEmpty()) {
            consume({}, QStringLiteral("Waiting for the verified network head"));
            return;
        }
        auto round = std::make_shared<WorkRound>();
        round->most = most;
        round->held = held;
        round->heard = std::move(heard);
        round->consume = std::move(consume);
        startWorkRound(round);
    }

    void readAuditActivity(qint64 after, const QString& hash, const QJsonArray& watched,
                           std::function<void(QJsonObject, QString)> consume)
    {
        if (!ready() || m_tip.isEmpty()) {
            consume({}, QStringLiteral("Waiting for the verified network head"));
            return;
        }
        auto request = m_request;
        auto url = request.url();
        url.setPath(QStringLiteral("/v1/audit-activity"));
        request.setUrl(url);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        const auto tip = m_tip;
        const auto height = m_height;
        const QJsonObject payload{{"head_hash", tip}, {"after", after}, {"after_hash", hash}, {"watched", watched}};
        if (payload == m_activityRequest && m_activityAge.isValid() && m_activityAge.elapsed() < 1500) {
            consume(m_activityView, {});
            return;
        }
        read(request, MaxAtlasBytes, [this, tip, height, after, watched, payload,
                 consume = std::move(consume)](QNetworkReply& reply, bool pinned) {
            const auto unavailable = QStringLiteral("Verified audit activity is unavailable at the current head");
            if (!pinned || !validResponse(reply, MaxAtlasBytes) || tip != m_tip || height != m_height) {
                consume({}, unavailable);
                return;
            }
            const auto result = QJsonDocument::fromJson(reply.readAll()).object();
            const auto view = result.value("view").toObject();
            const auto state = view.value("state").toObject();
            if (result.value("schema") != "PGN_LIGHT_AUDIT_ACTIVITY_V1" || result.value("genesis") != m_genesis ||
                    result.value("ready") != true || result.value("head_hash") != tip ||
                    result.value("head_height").toInteger(-1) != height || state.value("bestblockhash") != tip ||
                    state.value("height").toInteger(-1) != height) {
                consume({}, unavailable);
                return;
            }
            const auto error = wallet::validateAuditActivity(view, m_genesis, after, 64, watched);
            if (!error.isEmpty()) {
                consume({}, error);
                return;
            }
            const auto present = [this, payload, consume](const QJsonObject& complete) {
                m_activityRequest = payload;
                m_activityView = complete;
                m_activityAge.start();
                consume(complete, {});
            };
            if (!view.contains("gateway_audit_backlog")) {
                present(view);
                return;
            }
            readAuditBacklog(height, tip, [view, present](QJsonObject backlog) {
                auto complete = view;
                if (!backlog.isEmpty()) complete.insert("gateway_audit_backlog", backlog);
                present(complete);
            });
        }, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    }

    void readNetworkHistory(int span, std::function<void(QJsonObject, QString)> consume)
    {
        if (!ready() || m_tip.isEmpty() || (span != 86400 && span != 604800)) {
            consume({}, QStringLiteral("Waiting for the verified network head"));
            return;
        }
        const auto cached = m_networkHistory.value(span);
        if (cached.value("bestblockhash") == m_tip && cached.value("height").toInteger(-1) == m_height) {
            consume(cached, {});
            return;
        }
        auto request = m_request;
        auto url = request.url();
        url.setPath(QStringLiteral("/v1/network-history"));
        request.setUrl(url);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        const auto tip = m_tip;
        const auto height = m_height;
        const QJsonObject payload{{"head_hash", tip}, {"span", span}};
        read(request, MaxAtlasBytes, [this, tip, height, span, consume = std::move(consume)](QNetworkReply& reply, bool pinned) {
            const auto unavailable = QStringLiteral("Verified network history is unavailable at the current head");
            if (!pinned || !validResponse(reply, MaxAtlasBytes) || tip != m_tip || height != m_height) {
                consume({}, unavailable);
                return;
            }
            const auto result = QJsonDocument::fromJson(reply.readAll()).object();
            const auto metrics = result.value("metrics").toObject();
            if (result.value("schema") != "PGN_LIGHT_NETWORK_METRICS_V1" || result.value("genesis") != m_genesis ||
                    result.value("ready") != true || result.value("head_hash") != tip ||
                    result.value("head_height").toInteger(-1) != height || metrics.value("bestblockhash") != tip ||
                    metrics.value("height").toInteger(-1) != height || metrics.value("span_seconds").toInt() != span ||
                    !wallet::validateNetworkMetrics(metrics, m_genesis).isEmpty()) {
                consume({}, unavailable);
                return;
            }
            m_networkHistory.insert(span, metrics);
            consume(metrics, {});
        }, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    }

    static constexpr auto profileLeaderboardUnavailable = "Gold profile leaderboard unavailable on this peer";

    void readSocial(const QString& method, const QJsonArray& args,
                    std::function<void(QJsonValue, QString)> consume)
    {
        const auto unavailable = QStringLiteral("Verified Gold Social connection is unavailable");
        if (!m_ready || m_tip.isEmpty() || m_request.url().isEmpty()) {
            consume({}, unavailable);
            return;
        }
        auto request = m_request;
        auto url = request.url();
        url.setPath("/v1/social");
        request.setUrl(url);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        const auto tip = m_tip;
        const QJsonObject payload{{"head_hash", tip}, {"method", method}, {"args", args}};
        const bool blockHash = method == "getblockhash";
        const bool profileLeaderboard = method == "getpgnprofileleaderboard";
        read(request, MaxAtlasBytes, [this, tip, unavailable, blockHash, profileLeaderboard, consume = std::move(consume)](QNetworkReply& reply, bool pinned) {
            const auto bytes = reply.readAll();
            const auto packet = QJsonDocument::fromJson(bytes).object();
            if (profileLeaderboard && pinned && m_tip == tip && bytes.size() <= MaxAtlasBytes &&
                reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 400 &&
                packet.value("schema") == "PGN_LIGHT_ERROR_V1" && packet.value("error") == "invalid_scope") {
                consume({}, QString::fromLatin1(profileLeaderboardUnavailable));
                return;
            }
            const auto result = packet.value("result");
            static const QRegularExpression hash(QStringLiteral("\\A[0-9a-f]{64}\\z"));
            const bool scopedResult = blockHash ? hash.match(result.toString()).hasMatch() :
                result.toObject().value("genesis") == m_genesis;
            if (!pinned || reply.error() != QNetworkReply::NoError || bytes.size() > MaxAtlasBytes ||
                packet.value("schema") != "PGN_LIGHT_SOCIAL_V1" || packet.value("genesis") != m_genesis ||
                packet.value("ready") != true || packet.value("head_hash") != tip || m_tip != tip ||
                !scopedResult) {
                consume({}, unavailable);
                return;
            }
            consume(result, {});
        }, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    }

private:
    QHash<int, QJsonObject> m_networkHistory;
    QJsonObject m_activityRequest, m_activityView;
    QElapsedTimer m_activityAge;

    static constexpr int WorkPageRows = 100;
    static constexpr auto workUnavailable = "Verified network work is unavailable at the current head";

    struct WorkMerge
    {
        QString kind, tip;
        bool newestOnly = false;
        int offset, limit;
        QList<qsizetype> order;
        QList<wallet::PublicWorkSource> sources;
        QList<bool> usable;
        qsizetype waiting;
        std::function<void(QJsonObject, QString)> consume;
    };

    static constexpr qint64 WorkShelfMs = 60000, WorkPageMs = 10000;
    static constexpr int ReplySilentMs = 3000;

    // The last whole list of a node, kept while its first page says the same thing.
    struct WorkShelf { QString tip; QJsonObject face; wallet::PublicWorkSource source; QElapsedTimer age; };
    QHash<qsizetype, WorkShelf> m_workShelves;
    QString m_workListed;
    qint64 m_workList = 0;
    bool m_workAnswered = false;   // the last work page: a verified node answered, whatever it said
    bool m_workSlow = false;       // the last work page was still coming in when its time ran out

    struct WorkRound
    {
        struct Node { wallet::PublicWorkSource source; QJsonObject face; QString missing; int asked = 0; bool usable = false, kept = false, again = false, answered = false, slow = false; };
        int most = 0;
        qint64 held = 0;
        bool again = false, ended = false;
        QString tip;
        QList<qsizetype> order;
        QList<Node> nodes;
        qsizetype waiting = 0;
        std::function<bool()> heard;
        std::function<void(QJsonObject, QString)> consume;
    };

    void startWorkRound(const std::shared_ptr<WorkRound>& round)
    {
        round->tip = m_tip;
        round->order = requestOrder();
        const auto before = round->nodes;
        round->nodes = QList<WorkRound::Node>(round->order.size());
        for (qsizetype i = 0; i < before.size() && i < round->nodes.size(); ++i) round->nodes[i].asked = before.at(i).asked;
        round->waiting = round->order.size();
        for (qsizetype i = 0; i < round->order.size(); ++i) askWorkRound(round, i);
    }

    void askWorkRound(const std::shared_ptr<WorkRound>& round, qsizetype i)
    {
        const int offset = int(round->nodes.at(i).source.received);
        ++round->nodes[i].asked;
        readWorkPage({round->order.at(i)}, QStringLiteral("tickets"), offset, WorkPageRows, {},
                     [this, round, i, offset](QJsonObject view, QString error) {
            if (round->ended) return;
            if (!round->heard()) {
                round->ended = true;
                return;
            }
            auto& node = round->nodes[i];
            if (!error.isEmpty()) {
                // The pages already read of this node stay; a node that gave none is left out, as in tab 02.
                node.answered = m_workAnswered;
                node.slow = m_workSlow;
                node.usable = !node.source.view.isEmpty();
                node.source.pendingPrefixOnly = node.usable;
                if (node.usable) node.missing = node.slow ? QStringLiteral("your node is too slow to give the others") : QStringLiteral("your node did not give the others");
            } else {
                if (offset == 0) {
                    node.face = wallet::publicWorkFace(view.value("state").toObject(), view.value("audits").toArray());
                    const auto shelf = m_workShelves.constFind(round->order.at(i));
                    if (shelf != m_workShelves.cend() && shelf->tip == round->tip && shelf->age.elapsed() < WorkShelfMs &&
                        shelf->face == node.face) {
                        node.source = shelf->source;
                        node.usable = node.kept = true;
                        if (--round->waiting == 0) endWorkRound(round);
                        return;
                    }
                }
                const bool more = node.source.append(view);
                node.usable = true;
                if (node.source.changed && !std::exchange(node.again, true)) {
                    // Pages of two moments are never put together: this node is read again, once.
                    node.source = {};
                    askWorkRound(round, i);
                    return;
                }
                if (node.source.changed) {
                    node.source.changed = false;
                    node.source.pendingPrefixOnly = true;
                    node.missing = QStringLiteral("the others changed meanwhile");
                } else if (more && node.source.received < round->most) {
                    askWorkRound(round, i);
                    return;
                } else if (more) {
                    node.source.pendingPrefixOnly = true;
                    node.missing = QStringLiteral("Horizon stops there, to spare your node");
                }
            }
            if (--round->waiting == 0) endWorkRound(round);
        }, [round] {
            // Every piece that comes in is a sign of life, not only the end of a page.
            if (!round->ended && !round->heard()) round->ended = true;
        });
    }

    void endWorkRound(const std::shared_ptr<WorkRound>& round)
    {
        round->ended = true;
        if (round->tip != m_tip) {
            // A block came in the middle: these tickets are those of the block before. Asked again at the new one, once.
            if (ready() && !std::exchange(round->again, true)) {
                round->ended = false;
                startWorkRound(round);
            } else round->consume({}, QString::fromLatin1(workUnavailable));
            return;
        }
        QList<wallet::PublicWorkSource> sources;
        QStringList nodes;
        QString missing;
        int requests = 0;
        bool kept = true, answered = false, slow = false;
        for (qsizetype i = 0; i < round->nodes.size(); ++i) {
            const auto& node = round->nodes.at(i);
            requests = std::max(requests, node.asked);
            if (!node.usable) {
                answered = answered || node.answered;
                slow = slow || node.slow;
                m_workShelves.remove(round->order.at(i));
                continue;
            }
            sources.append(node.source);
            nodes.append(QString::number(round->order.at(i)));
            if (missing.isEmpty()) missing = node.missing;
            kept = kept && node.kept;
            if (node.kept) continue;
            if (!node.missing.isEmpty()) {
                m_workShelves.remove(round->order.at(i));
                continue;
            }
            WorkShelf shelf{round->tip, node.face, node.source, {}};
            shelf.age.start();
            m_workShelves.insert(round->order.at(i), shelf);
        }
        if (sources.isEmpty()) {
            round->consume(QJsonObject{{"answered", answered}, {"slow", slow}}, QString::fromLatin1(workUnavailable));
            return;
        }
        std::sort(nodes.begin(), nodes.end());
        const auto listed = nodes.join(',');
        const bool same = kept && round->held > 0 && round->held == m_workList && m_workListed == listed;
        m_workListed = listed;
        auto answer = same ? QJsonObject{{"same", true}} : wallet::PublicWorkMerge(sources).everything();
        if (!same) answer.insert("list", ++m_workList);
        answer.insert("asked", round->order.size());
        answer.insert("absent", round->order.size() - sources.size());
        answer.insert("requests", requests);
        answer.insert("nodes", listed);
        if (!missing.isEmpty()) answer.insert("missing", missing);
        round->consume(answer, {});
    }

    static QJsonObject workSnapshot(const QJsonObject& view)
    {
        auto page = view.value("state").toObject();
        page.insert("reports", view.value("reports"));
        page.insert("audits", view.value("audits"));
        return page;
    }

    void readWorkPage(const QList<qsizetype>& order, const QString& kind, int offset, int limit, const QString& id,
                      std::function<void(QJsonObject, QString)> consume, std::function<void()> progress = {})
    {
        auto request = m_request;
        auto url = request.url();
        url.setPath(QStringLiteral("/v1/work-view"));
        request.setUrl(url);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        const auto tip = m_tip;
        const auto height = m_height;
        QJsonObject payload{{"head_hash", tip}, {"kind", kind}, {"offset", offset}, {"limit", limit}};
        if (!id.isEmpty()) payload.insert("request_id", id);
        readAt(request, MaxAtlasBytes, [this, tip, height, kind, offset, limit, id,
                 consume = std::move(consume)](QNetworkReply& reply, bool pinned) {
            const auto unavailable = QString::fromLatin1(workUnavailable);
            // An HTTP refusal is an answer; a cut, a timeout or an unreachable address is none.
            m_workSlow = reply.error() != QNetworkReply::NoError && reply.property("pgn_work_slow").toBool();
            m_workAnswered = pinned && reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() > 0 &&
                (reply.error() == QNetworkReply::NoError || reply.error() >= QNetworkReply::ContentAccessDenied);
            if (!pinned || !validResponse(reply, MaxAtlasBytes) || tip != m_tip || height != m_height) {
                m_workFailure = QStringLiteral("answer refused: node identity %1, HTTP %2, %3, %4 bytes waiting, head %5")
                    .arg(pinned ? "verified" : "not verified")
                    .arg(reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt())
                    .arg(reply.error() == QNetworkReply::NoError ? QStringLiteral("no transport error") : reply.errorString())
                    .arg(reply.bytesAvailable())
                    .arg(tip == m_tip && height == m_height ? "unchanged" : "moved during the read");
                consume({}, unavailable);
                return;
            }
            const auto result = QJsonDocument::fromJson(reply.readAll()).object();
            const auto view = result.value("view").toObject();
            const auto state = view.value("state").toObject();
            if (result.value("schema") != "PGN_LIGHT_WORK_VIEW_V1" || result.value("genesis") != m_genesis ||
                    result.value("ready") != true || result.value("head_hash") != tip ||
                    result.value("head_height").toInteger(-1) != height || state.value("bestblockhash") != tip ||
                    state.value("height").toInteger(-1) != height) {
                m_workFailure = QStringLiteral("answer set aside: schema %1, ready %2, its head %3 at %4, page head %5 at %6, expected %7 at %8")
                    .arg(result.value("schema").toString(), result.value("ready").toBool() ? "yes" : "no",
                         result.value("head_hash").toString().left(12)).arg(result.value("head_height").toInteger(-1))
                    .arg(state.value("bestblockhash").toString().left(12)).arg(state.value("height").toInteger(-1))
                    .arg(tip.left(12)).arg(height);
                consume({}, unavailable);
                return;
            }
            m_workFailure.clear();
            const auto error = wallet::validatePublicWorkSnapshot(view, m_genesis, kind, offset, limit, id);
            consume(error.isEmpty() ? view : QJsonObject{}, error);
        }, QJsonDocument(payload).toJson(QJsonDocument::Compact), order, 0, false, std::move(progress));
    }

    void collectWork(const std::shared_ptr<WorkMerge>& merge, qsizetype source)
    {
        const int offset = int(merge->sources.at(source).received);
        readWorkPage({merge->order.at(source)}, merge->kind, offset, WorkPageRows, {},
                     [this, merge, source](QJsonObject view, QString error) {
            if (error.isEmpty()) {
                if (merge->sources[source].append(view, merge->newestOnly)) {
                    collectWork(merge, source);
                    return;
                }
                merge->usable[source] = true;
            }
            if (--merge->waiting == 0) presentWork(merge);
        });
    }

    void presentWork(const std::shared_ptr<WorkMerge>& merge)
    {
        QList<wallet::PublicWorkSource> sources;
        QList<qsizetype> nodes;
        for (qsizetype source = 0; source < merge->sources.size(); ++source) {
            if (merge->sources.at(source).changed) {
                merge->consume({}, QStringLiteral("Work changed · retry"));
                return;
            }
            if (!merge->usable.at(source)) continue;
            nodes.append(merge->order.at(source));
            sources.append(merge->sources.at(source));
        }
        if (sources.isEmpty() || merge->tip != m_tip) {
            merge->consume({}, QString::fromLatin1(workUnavailable));
            return;
        }
        const wallet::PublicWorkMerge merged(sources);
        const auto finish = [this, merge, merged](const QList<wallet::PublicWorkSource::Row>& confirmed) {
            const auto view = merged.page(merge->offset, merge->limit, confirmed);
            const auto error = wallet::validatePublicWorkSnapshot(view, m_genesis, merge->kind,
                                                                  merge->offset, merge->limit);
            if (error.isEmpty()) merge->consume(workSnapshot(view), {});
            else merge->consume({}, error);
        };
        if (merged.partial()) {
            // At least one first window contains only pending rows. Do not
            // walk its backlog to discover a count before drawing the table.
            finish({});
            return;
        }
        const auto span = merged.confirmedSpan(merge->offset, merge->limit);
        const auto complete = [this, merge, sources, nodes, span, finish](const QList<wallet::PublicWorkSource::Row>& rows) {
            addWorkDates(merge, sources, nodes, span, rows, finish);
        };
        if (merged.holds(span)) {
            complete(merged.held(span));
            return;
        }
        readWorkPage({nodes.first()}, merge->kind, int(merged.sourceOffset(span)), int(span.count), {},
                     [merge, complete, source = sources.first()](QJsonObject view, QString error) {
            if (!error.isEmpty()) merge->consume({}, error);
            else if (!source.sameRevision(view)) merge->consume({}, QStringLiteral("Work changed · retry"));
            else complete(wallet::PublicWorkSource::rows(view));
        });
    }

    // Fills the dates missing from the first node with those of the other nodes.
    void addWorkDates(const std::shared_ptr<WorkMerge>& merge, const QList<wallet::PublicWorkSource>& sources,
                      const QList<qsizetype>& nodes, wallet::PublicWorkMerge::Span span,
                      QList<wallet::PublicWorkSource::Row> rows,
                      std::function<void(const QList<wallet::PublicWorkSource::Row>&)> finish)
    {
        using Rows = QList<wallet::PublicWorkSource::Row>;
        if (sources.size() < 2 || std::all_of(rows.cbegin(), rows.cend(), wallet::PublicWorkSource::dated)) {
            finish(rows);
            return;
        }
        struct Dating { Rows rows; qsizetype waiting; };
        auto dating = std::make_shared<Dating>(Dating{std::move(rows), sources.size() - 1});
        const auto add = [dating, finish](const Rows& known) {
            wallet::PublicWorkSource::addDates(dating->rows, known);
            if (--dating->waiting == 0) finish(dating->rows);
        };
        for (qsizetype index = 1; index < sources.size(); ++index) {
            const auto& source = sources.at(index);
            if (span.offset + span.count <= source.confirmed.size()) {
                add(source.confirmed.mid(span.offset, span.count));
                continue;
            }
            readWorkPage({nodes.at(index)}, merge->kind, int(source.pending.size() + span.offset), int(span.count), {},
                         [add, source](QJsonObject view, QString error) {
                // Optional dates cannot cross a change in that peer's offset.
                add(error.isEmpty() && source.sameRevision(view) ? wallet::PublicWorkSource::rows(view) : Rows{});
            });
        }
    }

    QList<qsizetype> requestOrder() const
    {
        QList<qsizetype> order{m_preferred};
        for (qsizetype index = 0; index < m_endpoints.size(); ++index) {
            if (index != m_preferred) order.append(index);
        }
        return order;
    }

    void read(const QNetworkRequest& request, qint64 limit,
              std::function<void(QNetworkReply&, bool)> consume, const QByteArray& body = {})
    {
        readAt(request, limit, std::move(consume), body, requestOrder(), 0);
    }

    void readAt(QNetworkRequest request, qint64 limit, std::function<void(QNetworkReply&, bool)> consume,
                QByteArray body, QList<qsizetype> order, qsizetype attempt, bool exactWorkPeerUnavailable = false,
                std::function<void()> progress = {})
    {
        const auto index = order.at(attempt);
        const auto& endpoint = m_endpoints.at(index);
        auto url = request.url();
        url.setHost(endpoint.origin.host());
        url.setPort(endpoint.origin.port());
        request.setUrl(url);
        QElapsedTimer waited;
        waited.start();
        auto* reply = body.isEmpty() ? m_network.get(request) : m_network.post(request, body);
        const auto handshakePin = std::make_shared<std::optional<bool>>();
        connect(reply, &QNetworkReply::encrypted, this, [reply, endpoint, handshakePin,
                                                         publicHandshake = !m_privateAuthorities] {
            // Preserve the verified peer identity while the TLS connection is
            // live. A backend may release the certificate before finished().
            // Here the handshake has passed VerifyPeer with no error ignored.
            *handshakePin = checkPin(*reply, endpoint, publicHandshake);
            if (handshakePin->has_value() && !**handshakePin) reply->abort();
        });
        // A node's own gateway shows a certificate that the node made itself. Its key is pinned: the trust
        // errors of that certificate, and only those, are skipped. Windows refuses a self-made certificate
        // even when it is named as an authority, so every read of the node's own gateway failed there and
        // tab 02 fell back to the Core view (WIZZ, 9 Dec 2026). Another key, host or date still fails.
        if (m_privateAuthorities)
            connect(reply, &QNetworkReply::sslErrors, reply, [reply, pin = endpoint.pin](const QList<QSslError>& errors) {
                if (diagnostics::pinnedSelfSignedErrors(errors, reply->sslConfiguration().peerCertificate(), pin))
                    reply->ignoreSslErrors(errors);
            });
        reply->setReadBufferSize(limit + 1);
        auto* patience = new QTimer(reply);
        patience->setSingleShot(true);
        patience->setTimerType(Qt::PreciseTimer);
        connect(patience, &QTimer::timeout, reply, [reply] { if (reply->isRunning()) reply->abort(); });
        patience->start(ReplySilentMs);
        // A page of tickets on a slow line: what is cut is a silence of three seconds, not an answer that is coming in.
        // progress: somebody follows the bytes of this page, which may then take as long as they keep coming, a minute at most.
        if (url.path() == QStringLiteral("/v1/work-view"))
            connect(reply, &QNetworkReply::downloadProgress, patience,
                    [reply, patience, waited, progress, most = progress ? workTransferMs : WorkPageMs](qint64 received, qint64) {
                if (received <= 0) return;
                const auto left = std::clamp<qint64>(most - waited.elapsed(), 0, ReplySilentMs);
                reply->setProperty("pgn_work_slow", left < ReplySilentMs);
                patience->start(int(left));
                if (progress) progress();
            });
        connect(reply, &QIODevice::readyRead, this, [reply, limit] {
            if (reply->bytesAvailable() > limit) reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, index, limit, request, handshakePin,
                endpoint, consume = std::move(consume), body = std::move(body), order, attempt,
                exactWorkPeerUnavailable, waited, progress, host = endpoint.origin.host()]() mutable {
            // Without the handshake signal, a changed key needs its own public verification.
            const bool pinned = handshakePin->has_value() ? **handshakePin : checkPin(*reply, endpoint, false).value_or(false);
            const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            // No HTTP answer (cut, timed out, unreachable) or "busy, try later" counts as refused.
            if (onExchange)
                onExchange({host, waited.elapsed() / 1000.0,
                            status == 0 || status == 429 || status == 502 || status == 503 || status == 504});
            const bool healthy = pinned && validResponse(*reply, limit);
            const bool observesHead = reply->url().path() == "/v1/status";
            const auto observed = healthy && observesHead ? parseStatus(reply->peek(limit + 1)) : std::nullopt;
            const bool verifiedHead = observed && observed->ready;
            const auto query = reply->url().path() == "/v1/work-view"
                ? QJsonDocument::fromJson(body).object() : QJsonObject{};
            const auto requestId = query.value("request_id").toString();
            bool missingExactWork = false;
            if (healthy && !requestId.isEmpty()) {
                const auto response = QJsonDocument::fromJson(reply->peek(limit + 1)).object();
                const auto view = response.value("view").toObject();
                const auto state = view.value("state").toObject();
                const auto leases = state.value("leases");
                missingExactWork = response.value("schema") == "PGN_LIGHT_WORK_VIEW_V1" &&
                    response.value("genesis") == m_genesis && response.value("ready") == true &&
                    response.value("head_hash") == query.value("head_hash") &&
                    response.value("head_hash") == m_tip && view.value("request_id") == requestId &&
                    leases.isArray() && leases.toArray().isEmpty();
            }
            const bool temporarilyUnavailable = !pinned || status == 409 || status == 503 ||
                (status == 0 && reply->error() != QNetworkReply::NoError) ||
                (observesHead && !verifiedHead) || (!requestId.isEmpty() && !healthy);
            // An older peer rejects the name operations that another pinned peer supports.
            static const QStringList nameOperations{"getpgnparticipants", "getpgnprofilebinding", "submitsocialdisplaylink"};
            const bool unsupportedName = pinned && status == 400 && reply->url().path() == "/v1/social" &&
                nameOperations.contains(QJsonDocument::fromJson(body).object().value("method").toString());
            if ((temporarilyUnavailable || missingExactWork || unsupportedName) && attempt + 1 < order.size()) {
                const bool incomplete = exactWorkPeerUnavailable || (!requestId.isEmpty() && temporarilyUnavailable);
                readAt(request, limit, std::move(consume), std::move(body), std::move(order), attempt + 1, incomplete, std::move(progress));
            } else {
                if (verifiedHead) m_preferred = index;
                consume(*reply, pinned && !(missingExactWork && exactWorkPeerUnavailable));
            }
            reply->deleteLater();
        });
    }

    void refreshHead()
    {
        if (m_request.url().isEmpty() || m_reading) return;
        m_reading = true;
        read(m_request, MaxStatusBytes, [this](QNetworkReply& reply, bool pinned) {
            m_reading = false;
            const bool wasReady = ready();
            m_issue = readStatus(reply, pinned);
            if (m_headTimer) {
                const int wanted = ready() ? 20000 : 2000;
                if (m_headTimer->interval() != wanted) m_headTimer->setInterval(wanted);
            }
            if (m_issue.isEmpty() && onHead) onHead(m_height, m_tip);
            if (m_issue.isEmpty() && onNetworkSummary && !m_networkSummary.isEmpty()) onNetworkSummary(m_networkSummary);
            if (!onMetrics) return;
            if (!ready()) {
                if (wasReady) onMetrics({});
                return;
            }
            if (m_gatewayAuditBacklog) refreshAuditBacklog();
            // Another authenticated observation of the same tip refreshes its
            // metrics without fetching the same chain snapshot again.
            if (m_metrics.value("bestblockhash") == m_tip &&
                m_metrics.value("height").toInteger(-1) == m_height)
                publishMetrics();
            else refreshMetrics();
        });
    }

    void publishMetrics()
    {
        if (!onMetrics || !ready() || m_metrics.value("bestblockhash") != m_tip) return;
        auto snapshot = m_metrics;
        if (m_gatewayAuditBacklog)
            snapshot.insert("gateway_audit_backlog", m_auditBacklog);
        onMetrics(snapshot);
    }

    void refreshAuditBacklog()
    {
        readAuditBacklog(m_height, m_tip, [this, height = m_height, head = m_tip](QJsonObject backlog) {
            if (height != m_height || head != m_tip) return;
            m_auditBacklog = backlog.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(backlog);
            publishMetrics();
        });
    }

    void refreshMetrics()
    {
        auto request = m_request;
        auto url = request.url();
        url.setPath(QStringLiteral("/v1/network-metrics"));
        request.setUrl(url);
        read(request, MaxAtlasBytes, [this](QNetworkReply& reply, bool pinned) {
            if (!pinned || !validResponse(reply, MaxAtlasBytes)) return;
            const auto result = QJsonDocument::fromJson(reply.readAll()).object();
            const auto metrics = result.value("metrics").toObject();
            if (result.value("schema") != "PGN_LIGHT_NETWORK_METRICS_V1" ||
                result.value("genesis") != m_genesis || result.value("ready") != true ||
                result.value("head_height").toInteger(-1) != m_height ||
                result.value("head_hash") != m_tip || metrics.value("height").toInteger(-1) != m_height ||
                metrics.value("bestblockhash") != m_tip || !wallet::validateNetworkMetrics(metrics, m_genesis).isEmpty())
                return;
            m_metrics = metrics;
            publishMetrics();
        });
    }

    static bool validResponse(const QNetworkReply& reply, qint64 limit)
    {
        return reply.error() == QNetworkReply::NoError &&
               reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
               reply.bytesAvailable() <= limit;
    }

    struct Endpoint { QUrl origin; QByteArray pin; };

    // The pinned key, or at a public DNS name a renewed key that a public authority vouches for.
    static std::optional<bool> checkPin(const QNetworkReply& reply, const Endpoint& endpoint, bool handshakeVerifiedPublicly)
    {
        const auto session = reply.sslConfiguration();
        auto chain = session.peerCertificateChain();
        if (chain.isEmpty() && !session.peerCertificate().isNull()) chain = {session.peerCertificate()};
        using diagnostics::GatewayIdentity;
        const auto identity = diagnostics::gatewayIdentity(chain, endpoint.origin, endpoint.pin, handshakeVerifiedPublicly);
        if (identity == GatewayIdentity::Unknown) return std::nullopt;
        if (identity == GatewayIdentity::PublicAuthority) diagnostics::noteGatewayKeyChanged(endpoint.origin);
        return identity != GatewayIdentity::Differs;
    }

    struct HeadStatus { qint64 height; QString hash; bool ready; bool auditBacklog; QJsonObject network; };

    // The network word a full node of Beta 136 adds to its status; {} from an older one or when malformed.
    static QJsonObject networkSummary(const QJsonValue& value)
    {
        const auto summary = value.toObject();
        const auto coverage = summary.value("coverage").toObject();
        if (!QStringList{"fluid", "busy", "saturated", "unknown"}.contains(summary.value("state").toString()) ||
            !summary.value("reason").isString() || !coverage.value("proven").isDouble() || !coverage.value("known").isDouble())
            return {};
        return QJsonObject{{"state", summary.value("state")}, {"reason", summary.value("reason")}, {"coverage", coverage}};
    }

    std::optional<HeadStatus> parseStatus(const QByteArray& bytes) const
    {
        const auto status = QJsonDocument::fromJson(bytes).object();
        const auto height = status.value(QStringLiteral("head_height")).toInteger(-1);
        const auto head = status.value(QStringLiteral("head_hash")).toString();
        const auto ready = status.value(QStringLiteral("ready"));
        static const QRegularExpression hash(QStringLiteral("\\A[0-9a-f]{64}\\z"));
        if (status.value(QStringLiteral("schema")).toString() != QStringLiteral("PGN_LIGHT_STATUS_V1") ||
            status.value(QStringLiteral("genesis")).toString() != m_genesis ||
            height < 0 || !hash.match(head).hasMatch() || head == QString(64, '0') || !ready.isBool()) {
            return std::nullopt;
        }
        return HeadStatus{height, head, ready.toBool(), status.value("gateway_audit_backlog") == true,
                          networkSummary(status.value("network_index"))};
    }

    QString readStatus(QNetworkReply& reply, bool pinned)
    {
        if (!validResponse(reply, MaxStatusBytes)) {
            return QStringLiteral("The configured gateway is unavailable.");
        }
        if (!pinned) {
            return QStringLiteral("The configured gateway did not prove its expected identity.");
        }
        const auto status = parseStatus(reply.readAll());
        if (!status) return QStringLiteral("The configured gateway returned an invalid chain status.");
        if (status->hash != m_tip) m_auditBacklog = QJsonValue::Null;
        m_gatewayAuditBacklog = status->auditBacklog;
        m_height = status->height;
        m_tip = status->hash;
        m_ready = status->ready;
        m_networkSummary = status->network;
        return {};
    }

    static constexpr qint64 MaxStatusBytes = 4096;
    static constexpr qint64 MaxNetworkIndexBytes = 64 * 1024;
    QJsonObject m_networkSummary;
    static constexpr qint64 MaxOpenStatusBytes = 64 * 1024;
    static constexpr qint64 MaxAtlasBytes = 528 * 1024;
    QNetworkAccessManager m_network;
    QNetworkRequest m_request;
    QString m_genesis;
    bool m_monitorHead{true};
    QList<Endpoint> m_endpoints;
    // Private authorities were added to the system's: a handshake alone is no public verification.
    bool m_privateAuthorities{false};
    qsizetype m_preferred = 0;
    qint64 m_height{-1};
    QString m_tip;
    QJsonObject m_metrics;
    QJsonValue m_auditBacklog{QJsonValue::Null};
    QString m_backlogHead;
    QJsonObject m_backlogTotal;
    QElapsedTimer m_backlogAge;
    QList<std::pair<QString, std::function<void(QJsonObject)>>> m_backlogConsumers;
    bool m_gatewayAuditBacklog{false};
    bool m_ready{false};
    bool m_reading{false};
    QString m_issue{QStringLiteral("The C3 gateway is not configured.")};
    QString m_workFailure;
};

} // namespace pgn::app
