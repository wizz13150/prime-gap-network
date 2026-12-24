// Every reachable node must contribute its unsettled reports to the Work table.
// Usage: work_view_all_nodes_test <certificate.pem> <key.pem> [captured.json]
#include "app/horizon_light_status.h"
#include "ui/audit_activity_presentation.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QSslServer>
#include <QSslSocket>
#include <cstdio>

namespace {
const QString Genesis(QString::fromLatin1(pgn::app::GoldTestnetGenesis));
const QString Tip(64, 'b');
int failures = 0;

void check(bool passed, const QString& what)
{
    std::printf("%s %s\n", passed ? "ok  " : "FAIL", qPrintable(what));
    std::fflush(stdout);
    if (!passed) ++failures;
}

struct Row { QJsonObject lease, report, audit; };

QString identity(int group, int number) { return QString("%1%2").arg(group, 8, 16, QChar('1')).arg(number, 56, 16, QChar('0')); }

Row pendingRow(int group, int number, qint64 reported, bool audited = false)
{
    const auto id = identity(group, number + 1), root = QString(64, 'c');
    return {{{"request", id}, {"ticket_number", QString::number(group * 1000 + number)}, {"start", "1"}, {"end", "2"},
             {"report_root", root}, {"source", "gateway_pending"}, {"reported_time", reported},
             {"state", audited ? "audits_passed" : "submitted_pending_audits"}},
            {{"request_id", id}, {"report_root", root}, {"scientific_accepted", false}, {"source", "gateway_pending"}},
            {{"request_id", id}, {"audited", audited}, {"jobs", QJsonArray{}}}};
}

Row confirmedRow(int number)
{
    const auto id = identity(0xf, number + 1), root = QString(64, 'd');
    return {{{"request", id}, {"ticket_number", QString::number(number)}, {"start", "1"}, {"end", "2"},
             {"report_root", root}, {"state", "audits_passed"}},
            {{"request_id", id}, {"report_root", root}, {"block", QString(64, 'e')}, {"height", 1}},
            {{"request_id", id}, {"audited", true}, {"jobs", QJsonArray{}}}};
}

struct Node
{
    QList<Row> rows;
    QString tip = Tip;
    qint64 height = 85;
    int status = 200;
    int pages = 0;
    bool grows = false;   // one more ticket at each page asked
    int drip = 0;         // milliseconds between two pieces of a page; the page comes in five pieces
    bool cut = false;     // the first piece only
    QSslServer server;

    Node(const QSslConfiguration& tls)
    {
        server.setSslConfiguration(tls);
        if (!server.listen(QHostAddress::LocalHost)) qFatal("listen");
        QObject::connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [this] {
            while (auto* socket = server.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                const auto receive = [this, socket, buffer] {
                    buffer->append(socket->readAll());
                    const auto split = buffer->indexOf("\r\n\r\n");
                    if (split < 0) return;
                    const auto match = QRegularExpression("content-length: *(\\d+)", QRegularExpression::CaseInsensitiveOption)
                        .match(QString::fromLatin1(buffer->left(split)));
                    if (buffer->size() - split - 4 < match.captured(1).toInt()) return;
                    const bool isStatus = buffer->startsWith("GET /v1/status");
                    const bool isBacklog = buffer->startsWith("GET /v1/audit-backlog");
                    const auto body = QJsonDocument(isBacklog ? waiting() : isStatus ? head("PGN_LIGHT_STATUS_V1") : view(
                        QJsonDocument::fromJson(buffer->mid(split + 4)).object())).toJson(QJsonDocument::Compact);
                    buffer->clear();
                    const int code = isStatus ? 200 : status;
                    const QByteArray answer = "HTTP/1.1 " + QByteArray::number(code) + " X\r\nContent-Type: application/json\r\n"
                                  "Connection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
                    if (drip && !isStatus && !isBacklog) {
                        const auto piece = answer.size() / 5 + 1;
                        for (int k = 0; k < (cut ? 1 : 5); ++k)
                            QTimer::singleShot(k * drip, Qt::PreciseTimer, socket, [socket, answer, piece, k] {
                                socket->write(answer.mid(k * piece, piece));
                                if (k == 4) socket->disconnectFromHost();
                            });
                        return;
                    }
                    socket->write(answer);
                    socket->disconnectFromHost();
                };
                QObject::connect(socket, &QIODevice::readyRead, socket, receive);
                QObject::connect(socket, &QAbstractSocket::disconnected, socket, &QObject::deleteLater);
                receive();
            }
        });
    }

    QUrl origin() const { return QUrl("https://localhost:" + QString::number(server.serverPort())); }

    qint64 unsettled = 0, occupied = 0;
    QString positions = "0";

    QJsonObject waiting()
    {
        ++pages;
        auto answer = head("PGN_LIGHT_AUDIT_BACKLOG_V1");
        answer.insert("backlog", QJsonObject{{"scope", "gateway_signed_reports"}, {"complete", true}, {"checked", unsettled + 5},
            {"unsettled", unsettled}, {"pending_audits", 2 * unsettled}, {"available_audits", 2 * unsettled - occupied},
            {"occupied_audits", occupied}, {"gateway_recent_search", QJsonObject{{"scope", "gateway_signed_search_reports"},
                {"window_seconds", 600}, {"coverage_seconds", 600}, {"reported_positions", positions},
                {"reports", positions == "0" ? 0 : 3}, {"reporting_miners", positions == "0" ? 0 : 1}}}});
        return answer;
    }

    QJsonObject head(const char* schema) const
    {
        return {{"schema", schema}, {"genesis", Genesis}, {"ready", true}, {"head_hash", tip}, {"head_height", height}};
    }

    QJsonObject view(const QJsonObject& query)
    {
        ++pages;
        if (query.value("head_hash") != tip) { status = 409; return {}; }
        if (grows) rows.append(confirmedRow(5000 + pages));
        const auto request = query.value("request_id").toString();
        const int offset = query.value("offset").toInt(), limit = query.value("limit").toInt();
        QList<Row> page;
        if (request.isEmpty()) page = rows.mid(offset, limit);
        else for (const auto& row : rows) if (row.lease.value("request") == request) page.append(row);
        QJsonArray leases, reports, audits;
        for (const auto& row : page) { leases.append(row.lease); if (!row.report.isEmpty()) reports.append(row.report); if (!row.audit.isEmpty()) audits.append(row.audit); }
        QJsonObject result{{"schema", "PGN_WORK_VIEW_V1"}, {"kind", query.value("kind")}, {"offset", offset}, {"limit", limit},
            {"reports", reports}, {"audits", audits},
            {"state", QJsonObject{{"genesis", Genesis}, {"bestblockhash", tip}, {"height", height}, {"leases", leases},
                                  {"lease_offset", offset}, {"active_lease_count", rows.size()}, {"work_order", "live_then_confirmed"}}}};
        if (!request.isEmpty()) result.insert("request_id", request);
        auto answer = head("PGN_LIGHT_WORK_VIEW_V1");
        answer.insert("view", result);
        return answer;
    }
};

struct Table { QList<QJsonObject> rows; qint64 total = -1; QString error; int largest = 0; bool bound = true; };

class Horizon
{
public:
    Horizon(const QList<QUrl>& nodes, const QSslCertificate& certificate)
    {
        const auto pin = QCryptographicHash::hash(certificate.publicKey().toDer(), QCryptographicHash::Sha256).toHex();
        QJsonArray fallbacks;
        for (const auto& node : nodes.mid(1))
            fallbacks.append(QJsonObject{{"origin", node.toString()}, {"pin", QString::fromLatin1(pin)}});
        status = std::make_unique<pgn::app::HorizonLightStatus>(nullptr, Genesis, nodes.first(), pin,
            QList<QSslCertificate>{certificate}, false, fallbacks);
        status->observeNativeHead(85, Tip);
    }

    QJsonObject read(int offset, const QString& id, QString& error)
    {
        QEventLoop loop;
        QJsonObject result;
        bool done = false;
        // Same dispatch as NetworkWorkView::readWindow and the tab's workReader.
        const bool newestOnly = offset == 0 && id.isEmpty();
        status->readWorkView("tickets", offset, id.isEmpty() ? 100 : 1, id, [&](QJsonObject view, QString issue) {
            result = view; error = issue; done = true; loop.quit();
        }, newestOnly);
        QTimer::singleShot(15000, &loop, &QEventLoop::quit);
        if (!done) loop.exec();
        if (!done) error = "timeout";
        return result;
    }

    // The whole list in one reading, as the Block Explorer asks it. stop: the reader leaves after so many pages.
    qint64 last = 0;   // the list the caller holds
    int signs = 0;     // signs of life heard
    QJsonObject list(QString& error, bool known = false, int stop = -1)
    {
        QEventLoop loop;
        QJsonObject result;
        bool done = false;
        int heard = 0;
        status->readWorkList(5000, known ? last : 0, [&] { if (stop >= 0 && heard >= stop) { QTimer::singleShot(300, &loop, &QEventLoop::quit); return false; } ++heard; ++signs; return true; },
                             [&](QJsonObject value, QString issue) { result = value; error = issue; done = true; loop.quit(); });
        QTimer::singleShot(15000, &loop, &QEventLoop::quit);
        if (!done) loop.exec();
        if (!done) error = "no answer";
        if (result.contains("list")) last = result.value("list").toInteger();
        return result;
    }

    QJsonObject backlog()
    {
        QEventLoop loop;
        QJsonObject result;
        bool done = false;
        status->readAuditBacklog(85, Tip, [&](QJsonObject value) { result = value; done = true; loop.quit(); });
        QTimer::singleShot(15000, &loop, &QEventLoop::quit);
        if (!done) loop.exec();
        return result;
    }

    // Pages exactly as the Work table does.
    Table all()
    {
        Table table;
        for (int offset = 0;; offset += 100) {
            const auto view = read(offset, {}, table.error);
            if (!table.error.isEmpty()) return table;
            const auto leases = view.value("leases").toArray();
            QSet<QString> reports, audits;
            for (const auto& value : view.value("reports").toArray()) reports.insert(value.toObject().value("request_id").toString());
            for (const auto& value : view.value("audits").toArray()) audits.insert(value.toObject().value("request_id").toString());
            for (const auto& value : leases) {
                table.rows.append(value.toObject());
                const auto id = value.toObject().value("request").toString();
                table.bound = table.bound && reports.contains(id) && audits.contains(id);
            }
            table.largest = std::max(table.largest, int(leases.size()));
            table.total = view.value("active_lease_count").toInteger(-1);
            if (table.total < 0 && (offset != 0 || !view.contains("ticket_count_minimum"))) {
                table.error = "Missing work total during navigation";
                return table;
            }
            if (leases.isEmpty() || (table.total >= 0 && offset + leases.size() >= table.total)) return table;
        }
    }

    std::unique_ptr<pgn::app::HorizonLightStatus> status;
};

QSet<QString> ids(const QList<QJsonObject>& rows)
{
    QSet<QString> result;
    for (const auto& row : rows) result.insert(row.value("request").toString());
    return result;
}

QSet<QString> expected(const QList<Node*>& nodes)
{
    QSet<QString> result;
    for (const auto* node : nodes) for (const auto& row : node->rows) result.insert(row.lease.value("request").toString());
    return result;
}

void complete(const QString& name, Horizon& horizon, const QList<Node*>& nodes)
{
    const auto table = horizon.all();
    const auto wanted = expected(nodes);
    check(table.error.isEmpty(), name + ": page read " + table.error);
    check(ids(table.rows) == wanted, name + QString(": %1 of %2 tickets shown").arg((ids(table.rows) & wanted).size()).arg(wanted.size()));
    check(table.rows.size() == ids(table.rows).size(), name + ": no duplicate");
    check(table.total == wanted.size(), name + QString(": total %1").arg(table.total));
    check(table.largest <= 100 && table.bound, name + ": page bound, reports and audits attached");
    bool ordered = true, confirmed = false;
    qint64 last = std::numeric_limits<qint64>::max();
    for (const auto& row : table.rows) {
        if (row.value("source") != "gateway_pending") { confirmed = true; continue; }
        const auto time = row.value("reported_time").toInteger();
        ordered = ordered && !confirmed && time <= last;
        last = time;
    }
    check(ordered, name + ": newest unsettled reports first, then confirmed tickets");
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QFile keyFile(application.arguments().at(2));
    if (!keyFile.open(QIODevice::ReadOnly)) qFatal("key");
    const auto certificate = QSslCertificate::fromPath(application.arguments().at(1)).value(0);
    auto tls = QSslConfiguration::defaultConfiguration();
    tls.setLocalCertificate(certificate);
    tls.setPrivateKey(QSslKey(&keyFile, QSsl::Ec));
    tls.setPeerVerifyMode(QSslSocket::VerifyNone);

    QList<Row> confirmed;
    for (int i = 0; i < 241; ++i) confirmed.append(confirmedRow(i));
    const auto fill = [&confirmed](Node& node, int group, int pending, qint64 time) {
        for (int i = 0; i < pending; ++i) node.rows.append(pendingRow(group, i, time - i * 10));
        node.rows += confirmed;
    };

    { Node a(tls), b(tls); fill(a, 1, 11, 5000); fill(b, 2, 12, 5005);
      Horizon h({a.origin(), b.origin()}, certificate); complete("two nodes", h, {&a, &b});
      a.pages = b.pages = 0; QString error; h.read(0, {}, error);
      check(a.pages == 1 && b.pages <= 1, "two nodes: one request per node for the first page"); }
    { Node a(tls), b(tls), c(tls), d(tls); fill(a, 1, 3, 5000); fill(b, 2, 150, 9000); fill(c, 3, 0, 0); fill(d, 4, 230, 7000);
      Horizon h({a.origin(), b.origin(), c.origin(), d.origin()}, certificate); complete("four nodes, long queues", h, {&a, &b, &c, &d}); }
    { Node a(tls), b(tls); a.rows = {pendingRow(7, 1, 50)}; b.rows = {pendingRow(7, 1, 50, true), pendingRow(7, 2, 40)};
      a.rows += confirmed; b.rows += confirmed; Horizon h({a.origin(), b.origin()}, certificate); complete("shared report", h, {&a, &b});
      check(h.all().rows.value(0).value("state") == "audits_passed", "shared report: the most advanced state is kept"); }
    { Node a(tls), b(tls); fill(a, 1, 4, 100); fill(b, 2, 4, 100); const auto gone = b.origin(); b.server.close();
      Horizon h({a.origin(), gone}, certificate); complete("second node offline", h, {&a}); }
    { Node a(tls), b(tls); fill(a, 1, 4, 100); fill(b, 2, 4, 100); const auto gone = a.origin(); a.server.close();
      Horizon h({gone, b.origin()}, certificate); complete("first node offline", h, {&b}); }
    { Node a(tls), b(tls); fill(a, 1, 4, 100); fill(b, 2, 4, 100); b.tip = QString(64, 'a');
      Horizon h({a.origin(), b.origin()}, certificate); complete("second node on another head", h, {&a}); }
    { Node a(tls), b(tls); fill(a, 1, 4, 100); fill(b, 2, 4, 100);
      Horizon h({a.origin(), b.origin()}, certificate); QString error; const auto id = identity(2, 1);
      const auto view = h.read(0, id, error);
      check(error.isEmpty() && view.value("leases").toArray().size() == 1, "exact ticket held by the second node"); }
    { Node a(tls); fill(a, 1, 4, 100); Horizon h({a.origin()}, certificate); complete("single node", h, {&a}); }
    // 500 tickets in progress. The HTTP requests that reach a node, for one look at the whole list.
    for (const int count : {1, 2}) {
      Node a(tls), b(tls); const auto name = QString("whole list, %1 node(s)").arg(count);
      fill(a, 1, 500, 90000); for (auto& row : a.rows) if (row.lease.value("source") == "gateway_pending") row.lease.insert("state", "assigned"); b.rows = a.rows;
      Horizon h(count == 1 ? QList<QUrl>{a.origin()} : QList<QUrl>{a.origin(), b.origin()}, certificate); QString error;
      const auto asked = [&] { const int most = std::max(a.pages, b.pages); a.pages = b.pages = 0; return most; };
      asked(); for (int offset = 0; offset <= 500; offset += 100) h.read(offset, {}, error); const int page = asked();
      auto list = h.list(error); const int first = asked(); QSet<QString> seen; for (const auto& value : list.value("leases").toArray()) if (value.toObject().value("source") == "gateway_pending") seen.insert(value.toObject().value("request").toString());
      std::printf("      %d node(s), requests for one look: %d page by page, %d in one list\n", count, page, first);
      check(error.isEmpty() && seen.size() == 500 && !list.contains("missing"), name + QString(": %1 of 500 tickets %2").arg(seen.size()).arg(error));
      check(first == 6 && list.value("requests").toInt() == 6, name + QString(": %1 requests to a node instead of 6").arg(first));
      list = h.list(error, true); check(asked() == 1 && list.value("same").toBool() && !list.contains("leases"), name + ": nothing moved, one request");
      list = h.list(error); check(asked() == 1 && !list.contains("same") && list.value("leases").toArray().size() >= 500, name + ": a reader without the list gets it for one request");
      // The hours and the previews of a row may change at each answer: that is not a movement.
      for (auto* node : {&a, &b}) { node->rows[3].lease.insert("remaining_seconds", 12); node->rows[3].report.insert("observed", 7); }
      list = h.list(error, true); check(asked() == 1 && list.value("same").toBool(), name + ": a clock in the page is taken for a movement");
      a.rows[3].lease.insert("state", "audits_passed"); list = h.list(error, true);
      const int moved = a.pages, still = b.pages; asked(); check(moved == 6 && still == (count == 2 ? 1 : 0) && !list.value("same").toBool(), name + QString(": a ticket moved on one node, %1 and %2 requests").arg(moved).arg(still));
      Horizon other(count == 1 ? QList<QUrl>{a.origin()} : QList<QUrl>{a.origin(), b.origin()}, certificate);
      list = other.list(error, false, 2); check(asked() <= 3 && error == "no answer", name + ": nobody looks any more, the reading goes on"); error.clear(); }
    { // The list changes at each page: read again once, then what is known is given with the reason.
      Node a(tls); fill(a, 1, 250, 90000); Horizon h({a.origin()}, certificate); QString error; a.grows = true; const auto list = h.list(error);
      check(error.isEmpty() && list.value("missing").toString().contains("changed") && list.value("leases").toArray().size() == 100 && a.pages == 4, QString("a list that moves at each page: %1 tickets, %2 requests, %3").arg(list.value("leases").toArray().size()).arg(a.pages).arg(list.value("missing").toString())); }
    { // One node of two does not answer: its tickets are missing, and the reader knows that the nodes are not the same.
      Node a(tls), b(tls); fill(a, 1, 4, 100); fill(b, 2, 4, 100); Horizon h({a.origin(), b.origin()}, certificate); QString error; const auto both = h.list(error).value("nodes"); b.server.close(); const auto one = h.list(error, true);
      check(error.isEmpty() && both == "0,1" && one.value("nodes") == "0" && !one.value("same").toBool(), "the reader is not told that a node left");
      check(one.value("absent").toInt() == 1 && one.value("asked").toInt() == 2, "a node that gave nothing is not counted as absent"); }
    { // The reader shows a list read elsewhere meanwhile: "same" would keep it for this one.
      Node a(tls); fill(a, 1, 4, 100); Horizon h({a.origin()}, certificate); QString error; h.list(error); const auto first = h.last; h.last = 0; h.list(error); h.last = first;
      check(h.list(error, true).contains("leases"), "an older list is said to be the current one"); check(h.list(error, true).value("same").toBool(), "the current list is read again"); }
    { // Slow, refused, gone: three different things.
      Node a(tls); fill(a, 1, 4, 100); Horizon h({a.origin()}, certificate); QString error; QElapsedTimer t; a.drip = 1000; t.start(); auto list = h.list(error);
      check(error.isEmpty() && list.value("leases").toArray().size() >= 4 && t.elapsed() > 3500, QString("a page that takes %1 ms to come in is cut: %2").arg(t.elapsed()).arg(error));
      a.cut = true; t.restart(); list = h.list(error); check(!error.isEmpty() && !list.value("answered").toBool() && t.elapsed() < 5000, QString("a page that stops coming in is waited for %1 ms").arg(t.elapsed()));
      // More than ten seconds with a piece every 2.6: slow, never silent. Every piece is a sign of life. Past its time, it is said to be slow.
      a.cut = false; a.drip = 2600; h.signs = 0; t.restart(); list = h.list(error); check(error.isEmpty() && t.elapsed() > 10100, QString("a page that still comes in after ten seconds is cut at %1 ms: %2").arg(t.elapsed()).arg(error));
      check(h.signs >= 4, QString("%1 sign(s) of life for a page in five pieces").arg(h.signs));
      h.status->workTransferMs = 4000; a.drip = 1500; list = h.list(error); check(!error.isEmpty() && list.value("slow").toBool(), "a node too slow is taken for a silence"); h.status->workTransferMs = 60000;
      a.drip = 1000; a.cut = true; list = h.list(error); check(!error.isEmpty() && !list.value("slow").toBool(), "a silence is taken for slowness");
      a.cut = false; a.drip = 0; a.status = 503; list = h.list(error); check(!error.isEmpty() && list.value("answered").toBool(), "a refusal is taken for a silence");
      a.status = 200; a.server.close(); list = h.list(error); check(!error.isEmpty() && !list.value("answered").toBool(), "a node that is gone is said to answer"); }
    // Alex, 20 Dec 2026: at the start Horizon knows one node. Its reservation and its signed report were two rows of the
    // same ticket (1657 and 1790, grey and orange), in the order of their hours.
    for (const int nodes : {1, 2}) {
      Node a(tls), b(tls); fill(a, 1, 2, 100);
      const auto physical = identity(9, 1);
      auto report = pendingRow(9, 7, 300); auto& lease = report.lease;
      for (const auto& [key, value] : {std::pair{"ticket_request", QJsonValue(physical)}, {"report_staged", QJsonValue(true)},
               {"ticket_number", QJsonValue("1657")}, {"miner_script", QJsonValue("0014aa")}, {"issued_time", QJsonValue(1000)},
               {"deadline_time", QJsonValue(4600)}}) lease.insert(key, value);
      report.report.insert("ticket_request", physical); report.report.insert("miner_script", "0014aa");
      auto reservation = report; reservation.report = {}; reservation.audit = {};
      reservation.lease.insert("request", physical); reservation.lease.insert("state", "assigned");
      for (const char* key : {"report_root", "ticket_request", "report_staged", "reported_time"}) reservation.lease.remove(key);
      a.rows.prepend(reservation); a.rows.prepend(report); b.rows = a.rows.mid(2);
      Horizon h(nodes == 1 ? QList<QUrl>{a.origin()} : QList<QUrl>{a.origin(), b.origin()}, certificate);
      const auto table = h.all(); int rows = 0;
      for (const auto& row : table.rows) rows += row.value("ticket_number") == "1657";
      check(table.error.isEmpty() && rows == 1, QString("%1 node(s): a ticket with its reservation and its report is one row, found %2 %3").arg(nodes).arg(rows).arg(table.error)); }
    { Node a(tls), b(tls); fill(a, 1, 7, 100); fill(b, 2, 130, 100);
      const auto date = [](Node& node, int parity) {
          for (auto& row : node.rows) {
              if (row.lease.value("source") == "gateway_pending" || row.lease.value("ticket_number").toString().toInt() % 2 != parity) continue;
              row.lease.insert("issued_time", 1796556410); row.lease.insert("deadline_time", 1796600494);
              row.lease.insert("deadline_clock", "issuer_time");
          }
      };
      const auto dated = [](const QList<QJsonObject>& rows) {
          int count = 0;
          for (const auto& row : rows) count += row.value("source") != "gateway_pending" && row.value("issued_time").toInteger() == 1796556410 &&
              row.value("deadline_time").toInteger() == 1796600494 && row.value("deadline_clock") == "issuer_time";
          return count;
      };
      date(a, 0); date(b, 1);
      Horizon h({a.origin(), b.origin()}, certificate); complete("split dates", h, {&a, &b});
      const auto count = dated(h.all().rows); check(count == 241, QString("split dates: %1 of 241 confirmed tickets dated").arg(count));
      const auto gone = b.origin(); b.server.close(); Horizon alone({a.origin(), gone}, certificate); complete("split dates, one node offline", alone, {&a});
      const auto left = dated(alone.all().rows); check(left == 121, QString("split dates, one node offline: %1 dated").arg(left)); }

    if (argc > 3) {
        QFile file(application.arguments().at(3));
        if (!file.open(QIODevice::ReadOnly)) qFatal("capture");
        const auto captured = QJsonDocument::fromJson(file.readAll()).object();
        std::vector<std::unique_ptr<Node>> nodes;
        for (const auto& name : captured.keys()) {
            auto node = std::make_unique<Node>(tls);
            for (const auto& value : captured.value(name).toObject().value("pages").toArray()) {
                const auto page = value.toObject();
                if (page.value("kind") != "tickets") continue;
                const auto view = page.value("response").toObject().value("view").toObject();
                QHash<QString, QJsonObject> reports, audits;
                for (const auto& r : view.value("reports").toArray()) reports[r.toObject().value("request_id").toString()] = r.toObject();
                for (const auto& r : view.value("audits").toArray()) audits[r.toObject().value("request_id").toString()] = r.toObject();
                for (const auto& l : view.value("state").toObject().value("leases").toArray()) {
                    const auto id = l.toObject().value("request").toString();
                    node->rows.append({l.toObject(), reports[id], audits[id]});
                }
            }
            nodes.push_back(std::move(node));
        }
        QList<Node*> all; QList<QUrl> origins;
        for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) { all.append(it->get()); origins.append((*it)->origin()); }
        Horizon h(origins, certificate);
        complete("captured network", h, all);
    }
    {
        // The counters must cover the same nodes as the table: 10 reports on one node and 1 on the other make 11.
        Node alex(tls), wizz(tls);
        alex.unsettled = 10; alex.occupied = 7; alex.positions = "750000000000000";
        wizz.unsettled = 1; wizz.occupied = 2; wizz.positions = "250000000000000";
        Horizon both({wizz.origin(), alex.origin()}, certificate);
        const auto total = both.backlog();
        const auto counts = pgn::ui::auditBacklogCounts(total);
        check(counts && counts->reports == 11 && counts->pendingSlots == 22, "counters add both nodes");
        check(pgn::ui::auditActivityHeadline({{"gateway_audit_backlog", total}}) ==
              "Reports pending · 11 · 13 audits available · 9 in progress", "headline covers both nodes");
        const auto search = total.value("gateway_recent_search").toObject();
        check(search.value("reported_positions") == "1000000000000000" && search.value("reports").toInteger() == 6 &&
              search.value("reporting_miners").toInteger() == 1, "reported search adds both nodes, one miner counted once");
        const int asked = alex.pages + wizz.pages;
        both.backlog();
        check(alex.pages + wizz.pages == asked, "a second reading within ten seconds asks nothing more");
        alex.status = 503;
        Horizon one({wizz.origin(), alex.origin()}, certificate);
        const auto reachable = pgn::ui::auditBacklogCounts(one.backlog());
        check(reachable && reachable->reports == 1, "an unreachable node leaves the other one's count");
        alex.status = 200; alex.tip = QString(64, '9');
        Horizon forked({wizz.origin(), alex.origin()}, certificate);
        const auto same = pgn::ui::auditBacklogCounts(forked.backlog());
        check(same && same->reports == 1, "a node on another block is not counted");
        wizz.status = 503;
        Horizon none({wizz.origin(), alex.origin()}, certificate);
        check(none.backlog().isEmpty(), "no usable node gives no count instead of zero");
    }
    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
