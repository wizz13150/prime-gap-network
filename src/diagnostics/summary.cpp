#include "diagnostics/summary.h"
#include "diagnostics/summary_reader.h"
#include "diagnostics/timeline.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QRegularExpression>

#include <algorithm>

namespace pgn::diagnostics {
using namespace detail;
namespace {


QString eventLine(const QJsonObject& event)
{
    QStringList details;
    const auto detail = event.value("d").toObject();
    auto kind = event.value("kind").toString();
    if (kind == "miner_pending") kind = "miner report and receipt files";
    for (auto item = detail.begin(); item != detail.end(); ++item) {
        const auto value = item.value();
        const auto text = value.isArray() ? value.toVariant().toStringList().join("; ")
                          : value.isObject() ? QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact))
                                             : value.toVariant().toString();
        if (!text.isEmpty()) details.append(item.key() + '=' + text.simplified().left(120));
    }
    return QStringLiteral("  %1  %2  %3").arg(event.value("t").toString().left(19).replace('T', ' '),
                                              kind, details.join(", "));
}

} // namespace

Findings findings(const QJsonObject& report, const QJsonArray& history)
{
    return Reader(report, history).run();
}

QString summaryText(const QJsonObject& report, const QJsonArray& history)
{
    Reader reader(report, history);
    const auto found = findings(report, history);
    QStringList lines;
    lines << "PGN HORIZON DIAGNOSTIC - " + clock(reader.now);
    QStringList identity;
    if (report.value("role").isString()) identity << report.value("role").toString();
    for (const auto& value : reader.sample.value("software").toObject().value("components").toArray()) {
        const auto component = value.toObject();
        identity << component.value("id").toString() + ' ' + component.value("version").toString("unknown");
    }
    if (report.value("miner_address").isString()) identity << "miner " + report.value("miner_address").toString();
    lines << identity.join(" | ");
    const auto system = report.value("system").toObject();
    QStringList computer;
    if (system.contains("system")) computer << system.value("system").toString();
    for (const auto& value : system.value("displays").toArray()) {
        const auto display = value.toObject();
        computer << display.value("name").toString() + " driver " + display.value("driver_version").toString();
    }
    if (!computer.isEmpty()) lines << computer.join(" | ");

    lines << "" << "LIKELY PROBLEM";
    if (found.problems.isEmpty()) lines << "  No known problem was recognised.";
    for (qsizetype index = 0; index < found.problems.size(); ++index)
        lines << QStringLiteral("  %1. %2").arg(index + 1).arg(found.problems[index]);
    if (!found.notes.isEmpty()) lines << "" << "ALSO NOTED";
    for (const auto& text : found.notes) lines << "  - " + text;

    lines << "" << "CURRENT STATE";
    QStringList state{reader.requested ? "Mining is ON" : "Mining is OFF"};
    if (!reader.phase.isEmpty()) state << reader.phase;
    if (reader.ticket.contains("ticket_number"))
        state << (reader.ticket.value("work_role") == "audit" ? "audit of ticket " : "ticket ") + reader.ticket.value("ticket_number").toString();
    lines << "  " + state.join(", ");
    for (const auto& value : reader.sample.value("hardware").toObject().value("devices").toArray()) {
        const auto gpu = value.toObject();
        lines << QStringLiteral("  GPU: %1, %2 %, %3 C, %4 W").arg(gpu.value("name").toString())
            .arg(gpu.value("utilization_percent").toDouble()).arg(gpu.value("temperature_c").toDouble()).arg(gpu.value("power_watts").toDouble());
    }
    lines << "  Network: " + reader.sample.value("network").toObject().value("status").toString();
    for (const auto& value : reader.nodes) {
        const auto node = value.toObject();
        QStringList facts;
        if (!node.value("ok").toBool())
            facts << (node.contains("error") ? node.value("error").toString() : QStringLiteral("HTTP %1").arg(node.value("http_status").toInt()));
        else {
            facts << QStringLiteral("answers in %1 ms").arg(node.value("latency_ms").toInteger())
                  << QStringLiteral("height %1").arg(node.value("height").toInteger());
            if (node.contains("work_issuer_ready"))
                facts << (node.value("work_issuer_ready").toBool() ? "says it can issue tickets (not tested)" : "says it CANNOT issue tickets");
        }
        lines << QStringLiteral("  Node %1 (%2): %3").arg(node.value("host").toString(), node.value("node").toString(), facts.join(", "));
        for (const auto& entry : node.value("own_reports").toArray()) {
            const auto row = entry.toObject();
            QStringList audits;
            for (const auto& audit : row.value("audits").toArray()) audits << audit.toObject().value("state").toString();
            lines << QStringLiteral("    your ticket %1: %2%3").arg(row.value("ticket").toVariant().toString(),
                row.value("network_state").toString(), audits.isEmpty() ? QString{} : "; audits: " + audits.join(", "));
        }
    }
    const auto pending = reader.miner.value("pending_reports");
    if (pending.isArray()) {
        const auto [waiting, paid, unreadable, oldest] = reader.reportCounts();
        auto counts = waiting || !unreadable ? QStringLiteral("  Reports waiting: %1").arg(waiting)
                                             : QStringLiteral("  Reports waiting: count unavailable");
        if (waiting) counts += QStringLiteral(" (oldest %1 old)").arg(duration(oldest * minute));
        if (paid) counts += QStringLiteral(". Paid and kept in case the chain reorganizes: %1").arg(paid);
        if (unreadable) counts += QStringLiteral(". Unreadable or missing age: %1").arg(unreadable);
        lines << counts;
    }
    for (const auto& value : pending.toArray()) {
        const auto row = value.toObject();
        const auto age = row.value("age_min").toInteger(-1);
        if (row.value("stage") == "unreadable file" || age < 0 || age > std::numeric_limits<qint64>::max() / minute)
            continue;
        lines << QStringLiteral("  Pending report: ticket %1, %2, missing: %3, %4 old").arg(row.value("ticket").toString(),
            row.value("stage").toString(), row.value("missing").toString(), duration(age * minute));
    }
    for (const auto& value : reader.miner.value("retained_paid_reports").toArray()) {
        const auto row = value.toObject();
        lines << QStringLiteral("  Ticket %1: %2").arg(row.value("ticket").toString(), row.value("stage").toString());
    }

    QStringList events;
    for (qsizetype index = history.size(); index-- > 0 && events.size() < 40;) {
        const auto event = history[index].toObject();
        if (!silentInHistory(event.value("kind").toString())) events.prepend(eventLine(event));
    }
    lines << "" << "LAST EVENTS (UTC, all of them in history.jsonl)";
    if (events.isEmpty()) lines << "  None recorded.";
    lines += events;
    return lines.join("\r\n") + "\r\n";
}

} // namespace pgn::diagnostics
