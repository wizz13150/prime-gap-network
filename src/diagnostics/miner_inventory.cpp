#include "diagnostics/miner_inventory.h"
#include "diagnostics/redaction.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>

namespace pgn::diagnostics {
namespace {

constexpr int entryLimit = 24;

bool plainFile(const QFileInfo& file)
{
    return file.isFile() && !file.isSymLink() && !file.isJunction();
}

QJsonObject readObject(const QFileInfo& info, qint64 limit)
{
    QFile file(info.filePath());
    if (!plainFile(info) || info.size() > limit || !file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.read(limit)).object();
}

qint64 ageMinutes(const QFileInfo& file, qint64 nowMs)
{
    const auto created = file.birthTime().isValid() ? qMin(file.birthTime(), file.lastModified()) : file.lastModified();
    return qMax<qint64>(0, nowMs - created.toMSecsSinceEpoch()) / 60000;
}

QFileInfoList newest(const QDir& folder, const QStringList& names, QDir::Filters filters = QDir::Files)
{
    if (QFileInfo(folder.path()).isSymLink() || QFileInfo(folder.path()).isJunction()) return {};
    return folder.entryInfoList(names, filters | QDir::NoDotAndDotDot, QDir::Time).mid(0, entryLimit);
}

int given(const QJsonValue& answers)
{
    int count = 0;
    for (const auto& answer : answers.toArray()) count += !answer.isNull();
    return count;
}

// The report's own file says how far it got; it disappears once it is settled.
void stage(const QJsonObject& report, const QFileInfo& file, QJsonObject& row)
{
    const auto beside = [&](const char* suffix) {
        return QFileInfo::exists(file.dir().filePath(file.completeBaseName() + suffix));
    };
    const bool pledged = report.value("early_pledge").isObject();
    const int answers = qMax(given(report.value("early_answers")), given(report.value("early_remote_answers")));
    if (!report.value("staged_parent").isString()) {
        row.insert("stage", "computed, not accepted by a node yet");
        row.insert("missing", "a node must accept the report");
    } else if (beside(".receipt")) {
        row.insert("stage", "final receipt ready");
        row.insert("missing", "a block must include it");
    } else if (!pledged) {
        row.insert("stage", "report sent");
        row.insert("missing", "a block must include it, then two audits");
    } else if (report.value("early_receipt_head").isString()) {
        row.insert("stage", "audited and sent");
        row.insert("missing", "a block must include it");
    } else if (answers >= 2) {
        row.insert("stage", "both audits done");
        row.insert("missing", "a node must accept the audits");
    } else {
        row.insert("stage", "waiting for audits");
        row.insert("missing", QStringLiteral("%1 of 2 audits").arg(2 - answers));
    }
}

QJsonArray pendingReports(const QDir& state, qint64 nowMs, MinerIdentity& identity)
{
    static const QRegularExpression hash("\\A[0-9a-f]{64}\\z");
    QJsonArray rows;
    for (const auto& file : newest(QDir(state.filePath("compact-audits")), {"*.json"})) {
        const auto request = file.completeBaseName();
        const auto report = readObject(file, 16384);
        if (!hash.match(request).hasMatch() || report.isEmpty()) {
            rows.append(QJsonObject{{"stage", "unreadable file"}, {"age_min", ageMinutes(file, nowMs)}});
            continue;
        }
        identity.requests.append(request);
        if (identity.script.isEmpty()) identity.script = report.value("owner").toString();
        // A node shows ticket numbers from one.
        const auto range = report.value("range");
        const auto number = (range.isString() ? range.toString().toLongLong() : range.toInteger(-1)) + 1;
        QJsonObject row{{"ticket", QString::number(number)}, {"age_min", ageMinutes(file, nowMs)}, {"round", report.value("round")},
                        {"last_change_min", qMax<qint64>(0, nowMs - file.lastModified().toMSecsSinceEpoch()) / 60000}};
        stage(report, file, row);
        rows.append(row);
    }
    return rows;
}

QJsonObject lastFailure(const QDir& state, qint64 nowMs)
{
    const QFileInfo file(state.filePath("supervisor/last-worker-failure.json"));
    const auto source = readObject(file, 4096);
    static const QRegularExpression identifier("\\A[A-Za-z_][A-Za-z0-9_.]{0,63}\\z");
    static const QRegularExpression hostName("\\A[A-Za-z0-9.-]{1,253}\\z");
    static const QRegularExpression route("\\A/[A-Za-z0-9/_-]{1,80}\\z");
    if (!identifier.match(source.value("type").toString()).hasMatch()) return {};
    QJsonObject failure{{"type", source.value("type")}, {"recorded", file.lastModified().toUTC().toString(Qt::ISODate)},
                        {"age_min", qMax<qint64>(0, nowMs - file.lastModified().toMSecsSinceEpoch()) / 60000}};
    for (const auto* field : {"errno", "winerror", "returncode"})
        if (source.value(field).isDouble()) failure.insert(field, source.value(field).toInt());
    if (source.value("retrying").isBool()) failure.insert("retrying", source.value("retrying"));
    // Recent mining programs also say which node answered what.
    const auto seen = source.value("work_observation").toObject();
    QJsonObject request;
    if (hostName.match(seen.value("host").toString()).hasMatch()) request.insert("node", seen.value("host"));
    if (seen.value("port").isDouble()) request.insert("port", seen.value("port").toInt());
    if (route.match(seen.value("route").toString()).hasMatch()) request.insert("request", seen.value("route"));
    if (seen.value("http_status").isDouble()) request.insert("http_status", seen.value("http_status").toInt());
    if (!request.isEmpty()) failure.insert("node_request", request);
    QJsonArray frames;
    for (const auto& value : source.value("frames").toArray()) {
        const auto frame = value.toObject();
        const auto name = frame.value("file").toString(), function = frame.value("function").toString();
        if (frames.size() < 8 && identifier.match(name).hasMatch() && identifier.match(function).hasMatch())
            frames.append(QStringLiteral("%1:%2 %3").arg(name).arg(frame.value("line").toInt()).arg(function));
    }
    failure.insert("where", frames);
    return failure;
}

// Which node's turn it is to issue the next ticket, as the miner remembers it.
QJsonArray workRoutes(const QDir& state, qint64 nowMs)
{
    QJsonArray rows;
    const QDir root(state.filePath("work-request-rounds"));
    for (const auto& epoch : newest(root, {}, QDir::Dirs)) {
        for (const auto& file : newest(QDir(epoch.filePath()), {"*.json"})) {
            const auto route = readObject(file, 4096);
            if (route.isEmpty() || rows.size() >= 8) continue;
            QJsonObject row{{"epoch", epoch.fileName().left(10)}, {"age_min", ageMinutes(file, nowMs)}};
            for (const auto* key : {"logical_round", "wire_round"})
                if (route.value(key).isDouble()) row.insert(key, route.value(key));
            if (route.value("issuer").isString()) row.insert("issuer", route.value("issuer").toString().left(12));
            rows.append(row);
        }
    }
    return rows;
}

QJsonArray recentTickets(const QDir& state, qint64 nowMs)
{
    QJsonArray rows;
    const QFileInfoList folders = newest(QDir(state.filePath("tickets")), {}, QDir::Dirs);
    for (const auto& folder : folders.mid(0, 8)) {
        const QDir ticket(folder.filePath());
        QJsonArray present;
        for (const auto* name : {"engine-status.json", "report.json", "network-report.json", "gold-network-acceptance.json",
                                 "worker.log"})
            if (plainFile(QFileInfo(ticket.filePath(name)))) present.append(name);
        QJsonObject row{{"id", folder.fileName().left(10)}, {"files", present},
                        {"last_change_min", qMax<qint64>(0, nowMs - folder.lastModified().toMSecsSinceEpoch()) / 60000}};
        const auto engine = readObject(QFileInfo(ticket.filePath("engine-status.json")), 65536);
        for (const auto* key : {"state", "phase", "status", "progress", "error"})
            if (engine.value(key).isString() || engine.value(key).isDouble()) row.insert(key, engine.value(key));
        rows.append(row);
    }
    return rows;
}

QJsonObject waitingFiles(const QDir& state, qint64 nowMs)
{
    QJsonObject files;
    for (const auto* name : {"gold-pending-publication.json", "provisional-gold-ticket.json", "pause.request"}) {
        const QFileInfo file(state.filePath(name));
        if (plainFile(file)) files.insert(name, QJsonObject{{"age_min", ageMinutes(file, nowMs)}, {"bytes", file.size()}});
    }
    return files;
}

} // namespace

QJsonObject minerListing(const QString& stateDirectory, qint64 nowMs)
{
    const QDir state(stateDirectory);
    if (!state.exists()) return {{"available", false}};
    QJsonArray reports;
    for (const auto& file : newest(QDir(state.filePath("compact-audits")), {"*.json", "*.receipt"}))
        reports.append(QJsonObject{{"file", file.completeBaseName().left(10) + '.' + file.suffix()},
                                   {"changed", file.lastModified().toUTC().toString(Qt::ISODate)}});
    QJsonObject result{{"available", true}, {"report_files", reports}, {"waiting_files", waitingFiles(state, nowMs)},
                       {"audits_to_deliver", qint64(newest(QDir(state.filePath("compact-audit-answers")), {"*.json"}).size())}};
    const auto failure = lastFailure(state, nowMs);
    if (!failure.isEmpty()) result.insert("last_failure", failure);
    return result;
}

MinerInventory minerInventory(const QString& stateDirectory, qint64 nowMs)
{
    const QDir state(stateDirectory);
    MinerInventory result;
    if (!state.exists()) {
        result.description = {{"available", false}};
        return result;
    }
    QJsonObject& description = result.description;
    description.insert("available", true);
    description.insert("pending_reports", pendingReports(state, nowMs, result.identity));

    QJsonArray deliveries;
    for (const auto& file : newest(QDir(state.filePath("compact-audit-answers")), {"*.json"})) {
        const auto saved = readObject(file, 1024 * 1024);
        QJsonObject row{{"age_min", ageMinutes(file, nowMs)}};
        const QUrl gateway(saved.value("gateway").toString());
        if (!gateway.host().isEmpty()) row.insert("node", gateway.host());
        const auto expires = saved.value("expires_at").toInteger();
        if (expires > 0) row.insert("expires_in_min", (expires * 1000 - nowMs) / 60000);
        deliveries.append(row);
    }
    description.insert("audits_waiting_for_delivery", deliveries);

    description.insert("waiting_files", waitingFiles(state, nowMs));
    description.insert("followups", qint64(QDir(state.filePath("gold-followups")).entryList(QDir::Files).size()));

    QJsonArray cursors;
    for (const auto& file : newest(state, {"planned-work-cursor*.json"})) {
        const auto cursor = readObject(file, 16384);
        QJsonObject row{{"last_change_min", qMax<qint64>(0, nowMs - file.lastModified().toMSecsSinceEpoch()) / 60000}};
        if (cursor.value("round").isDouble()) row.insert("round", cursor.value("round"));
        if (cursor.value("anchor").isString()) row.insert("anchor", cursor.value("anchor").toString().left(10));
        cursors.append(row);
    }
    description.insert("ticket_cursor", cursors);
    description.insert("ticket_routes", workRoutes(state, nowMs));
    description.insert("recent_tickets", recentTickets(state, nowMs));
    const auto failure = lastFailure(state, nowMs);
    if (!failure.isEmpty()) description.insert("last_failure", failure);
    return result;
}

QByteArray logTail(const QString& path, qint64 maximumBytes, bool withoutWalletLines)
{
    QFile file(path);
    if (!plainFile(QFileInfo(path)) || !file.open(QIODevice::ReadOnly)) return {};
    const auto start = qMax<qint64>(0, file.size() - maximumBytes);
    file.seek(start);
    auto bytes = file.read(maximumBytes);
    if (start > 0) bytes.remove(0, bytes.indexOf('\n') + 1);
    static const QRegularExpression wallet("wallet|keypool|descriptor", QRegularExpression::CaseInsensitiveOption);
    // Results belong to the miner: no found gap and no table of numbers.
    static const QRegularExpression gap("\\bgaps?\\b.*\\d{12,}", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression table("(?:\\d{2,}[\\s,;|]+){8,}");
    const auto& redactor = sharedRedactor();
    QStringList lines;
    const auto source = QString::fromUtf8(bytes).split('\n');
    for (const auto& line : source) {
        if (withoutWalletLines && wallet.match(line).hasMatch()) continue;
        if (line.startsWith('{')) {
            const auto packet = QJsonDocument::fromJson(line.toUtf8()).object();
            lines.append(packet.isEmpty() ? QStringLiteral("<unreadable data removed>")
                                          : QString::fromUtf8(QJsonDocument(redactor.object(packet)).toJson(QJsonDocument::Compact)));
        } else if (gap.match(line).hasMatch() || table.match(line).hasMatch()) lines.append("<results removed>");
        else lines.append(line);
    }
    return redactor.text(lines.join('\n')).toUtf8();
}

} // namespace pgn::diagnostics
