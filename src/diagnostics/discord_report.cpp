#include "diagnostics/discord_report.h"
#include "diagnostics/redaction.h"
#include "diagnostics/timeline.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QRegularExpression>
#include <QStringList>

namespace pgn::diagnostics {
namespace {

QString symbol(CheckState state)
{
    switch (state) {
    case CheckState::Ok: return QStringLiteral("✓");
    case CheckState::Watch: return QStringLiteral("!");
    case CheckState::Problem: return QStringLiteral("✕");
    case CheckState::NotMeasured: return QStringLiteral("?");
    case CheckState::Waiting: return QStringLiteral("⋯");
    case CheckState::NotApplicable: return QStringLiteral("–");
    }
    return {};
}

QString clip(const QString& text, int length)
{
    return text.size() <= length ? text : text.left(length - 1).trimmed() + QStringLiteral("…");
}

QString utc(const QJsonValue& value, const char* format)
{
    const auto time = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    return time.isValid() ? time.toUTC().toString(QString::fromLatin1(format)) : QString{};
}

// crash.txt is local text. Copy only fields emitted by leaveMarker, never a path or an arbitrary module name.
QString crashSignature(const QJsonObject& crash)
{
    const auto detail = crash.value("detail").toString();
    if (detail.startsWith("unhandled C++ error code 0x00000000 in unknown at +0x0"))
        return detail.contains(" type St9bad_alloc") ? QStringLiteral("unhandled C++ error (out of memory)") : QStringLiteral("unhandled C++ error");
    static const QRegularExpression marker(
        R"(\Aexception code (0x[0-9a-f]{8}) in ([A-Za-z0-9_.-]{1,80}) at (\+0x[0-9a-f]{1,16})\z)");
    static const QStringList known{"PGN-Horizon.exe", "Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll", "Qt6Network.dll",
        "ntdll.dll", "kernelbase.dll", "ucrtbase.dll", "vcruntime140.dll", "msvcp140.dll", "nvwgf2umx.dll", "nvoglv64.dll"};
    const auto match = marker.match(detail);
    if (!match.hasMatch()) return {};
    const auto module = match.captured(2);
    return QStringLiteral("%1 in %2 at %3").arg(match.captured(1),
        known.contains(module, Qt::CaseInsensitive) ? module : QStringLiteral("unknown"), match.captured(3));
}

QString workerSignature(const QJsonObject& failure)
{
    static const QStringList known{"CalledProcessError", "TimeoutExpired", "BrokenPipeError", "PermissionError",
        "FileNotFoundError", "OSError", "ValueError", "TypeError", "KeyError", "IndexError", "AttributeError",
        "JSONDecodeError", "OperationalError", "DatabaseError", "SessionControllerBusy", "WorkConnectionError",
        "WorkServiceUnavailable", "WorkNotAssigned", "WorkClockDiffers", "WorkHeadChanged", "WorkPlanChanged",
        "WorkPlanInactive", "_RetryableWorkResponse"};
    const auto type = failure.value("type").toString();
    QStringList fields{known.contains(type) ? type : QStringLiteral("other error")};
    for (const auto* key : {"errno", "winerror", "returncode"})
        if (failure.value(key).isDouble()) fields << QString::fromLatin1(key) + '=' + QString::number(failure.value(key).toInt());
    const auto http = failure.value("node_request").toObject().value("http_status").toInt();
    if (http >= 100 && http <= 599) fields << QStringLiteral("HTTP %1").arg(http);
    static const QRegularExpression frame(
        R"(\A((?:desktop_light_worker|light_work_client|light_ticket_cycle|light_owned_progress|compact_audit_worker|)"
        R"(compact_gold_batches|self_reservations|horizon_gold_candidates)\.py:[1-9][0-9]{0,5}) [A-Za-z_][A-Za-z0-9_.]{0,63}\z)");
    const auto where = failure.value("where").toArray();
    for (qsizetype i = where.size(); i-- > 0;) {
        const auto match = frame.match(where.at(i).toString());
        if (match.hasMatch()) {
            fields << match.captured(1);
            break;
        }
    }
    if (failure.value("retrying").toBool()) fields << "retrying";
    return fields.join(' ');
}

// One event in a few words: its time, its kind and two short details.
QString eventText(const QJsonObject& event)
{
    QStringList details;
    const auto d = event.value("d").toObject();
    for (auto item = d.begin(); item != d.end() && details.size() < 2; ++item) {
        const auto value = item.value();
        if (value.isObject() || value.isArray()) continue;
        const auto text = value.toVariant().toString().simplified();
        if (!text.isEmpty()) details << item.key() + '=' + clip(text, 32);
    }
    return publicText(QStringLiteral("%1 %2%3").arg(utc(event.value("t"), "HH:mm"), event.value("kind").toString(),
                                                     details.isEmpty() ? QString{} : ' ' + details.join(", ")));
}

} // namespace

QString reportReference(const QJsonObject& report)
{
    const auto seed = report.value("generated").toString() + '|' + report.value("recorder").toObject().value("session").toVariant().toString();
    const auto hex = QString::fromLatin1(QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha256).toHex().left(8)).toUpper();
    return hex.left(4) + '-' + hex.mid(4);
}

QString publicText(QString text)
{
    // Every local folder, with or without an account name: its role is enough.
    static const QRegularExpression windows(QStringLiteral("(?<![A-Za-z])[A-Za-z]:[\\\\/][^\\s\"';,)]*[^\\s\"';,).]"));
    static const QRegularExpression posix(QStringLiteral("(?<![\\w.])/(home|Users|mnt|tmp|var|opt|usr|root|media|srv)/[^\\s\"';,)]*[^\\s\"';,).]"));
    static const QRegularExpression share(QStringLiteral("\\\\\\\\[^\\s\"';,)]+"));
    // The unique number of a graphics card.
    static const QRegularExpression gpu(QStringLiteral("\\bGPU-[0-9A-Fa-f]{8}(-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}\\b"));
    text.replace(windows, QStringLiteral("<local folder>"))
        .replace(posix, QStringLiteral("<local folder>"))
        .replace(share, QStringLiteral("<network folder>"))
        .replace(gpu, QStringLiteral("<gpu>"));
    return sharedRedactor().text(text);
}

QString discordReport(const QList<Check>& checks, const QJsonObject& report, const QJsonArray& history)
{
    const auto n = countChecks(checks);
    const auto sample = report.value("sample").toObject();
    QStringList head;
    head << QStringLiteral("**PGN Horizon health** · ref %1 · %2").arg(reportReference(report), utc(report.value("generated"), "yyyy-MM-dd HH:mm 'UTC'"));
    QStringList identity;
    if (report.value("role").isString()) identity << report.value("role").toString();
    for (const auto& value : sample.value("software").toObject().value("components").toArray()) {
        const auto c = value.toObject();
        identity << c.value("id").toString() + ' ' + c.value("version").toString("unknown");
    }
    if (!identity.isEmpty()) head << publicText(identity.join(QStringLiteral(" · ")));
    QStringList counts;
    if (n.problem) counts << QStringLiteral("%1 problem%2").arg(n.problem).arg(n.problem > 1 ? "s" : "");
    if (n.watch) counts << QStringLiteral("%1 to watch").arg(n.watch);
    counts << QStringLiteral("%1 OK").arg(n.ok);
    if (n.waiting) counts << QStringLiteral("%1 waiting").arg(n.waiting);
    if (n.notMeasured) counts << QStringLiteral("%1 not measured").arg(n.notMeasured);
    head << "Result: " + counts.join(QStringLiteral(" · "));

    // The lines that are not green, problems first.
    QStringList lines;
    for (const auto state : {CheckState::Problem, CheckState::Watch, CheckState::Waiting}) {
        for (const auto& c : checks) {
            if (c.state != state) continue;
            auto text = symbol(c.state) + ' ' + c.id + ' ' + c.title;
            if (c.state == CheckState::Waiting && !c.dependsOn.isEmpty()) text += " (waits for " + c.dependsOn + ')';
            else if (!c.evidence.isEmpty()) text += QStringLiteral(" — ") + publicText(c.evidence);
            lines << text;
        }
    }

    QStringList facts;
    const auto observer = report.value("observer").toObject();
    if (observer.contains("chain_height")) facts << QStringLiteral("Chain height %1").arg(observer.value("chain_height").toInteger());
    QStringList nodes;
    for (const auto& value : report.value("nodes").toArray()) {
        const auto node = value.toObject();
        nodes << node.value("host").toString() + ' ' +
                     (node.value("ok").toBool() ? QStringLiteral("%1 ms h%2").arg(node.value("latency_ms").toInteger()).arg(node.value("height").toInteger())
                                                : node.contains("http_status") && node.value("http_status").toInt()
                                                      ? QStringLiteral("HTTP %1").arg(node.value("http_status").toInt())
                                                      : QStringLiteral("no answer"));
    }
    if (!nodes.isEmpty()) facts << "Nodes: " + nodes.join(QStringLiteral(", "));
    const auto peers = sample.value("network").toObject().value("peers");
    if (peers.isDouble()) facts << QStringLiteral("Core peers %1").arg(peers.toInt());

    // Keep the latest failures even when routine events or long check results fill the message.
    constexpr auto when = "yyyy-MM-dd HH:mm:ss";
    QJsonObject crash;
    auto failure = report.value("miner").toObject().value("last_failure").toObject();
    auto failed = utc(failure.value("recorded"), when);
    QStringList events;
    for (qsizetype i = history.size(); i-- > 0;) {
        const auto event = history[i].toObject();
        const auto kind = event.value("kind");
        if (kind == "previous_session_crashed") {
            if (crash.isEmpty()) crash = event.value("d").toObject();
        } else if (kind == "miner_failure") {
            const auto candidate = event.value("d").toObject();
            const auto at = utc(candidate.value("recorded"), when);
            if (at > failed) {
                failure = candidate;
                failed = at;
            }
        } else if (!silentInHistory(kind.toString()) && events.size() < 6) {
            events.prepend(eventText(event));
        }
    }
    const auto signature = crashSignature(crash);
    const auto crashed = utc(crash.value("crash_utc"), when);
    if (!signature.isEmpty() && !crashed.isEmpty()) head << "Horizon crash " + crashed + " UTC: " + publicText(signature);
    if (!failed.isEmpty()) head << "Last miner error " + failed + " UTC: " + publicText(workerSignature(failure));

    // Fit one Discord message: fewer events, then shorter evidence, then fewer lines.
    const auto compose = [&](int eventCount, int evidenceLength, int lineCount) {
        QStringList out = head;
        int shown = 0;
        for (const auto& line : lines) {
            if (shown == lineCount) break;
            out << clip(line, evidenceLength);
            ++shown;
        }
        if (shown < lines.size()) out << QStringLiteral("… and %1 more line(s)").arg(lines.size() - shown);
        if (!facts.isEmpty()) out << publicText(facts.join(QStringLiteral(" · ")));
        if (eventCount > 0 && !events.isEmpty()) {
            out << QStringLiteral("Last events (UTC):");
            for (const auto& e : events.mid(qMax<qsizetype>(0, events.size() - eventCount))) out << "  " + e;
        }
        return out.join('\n');
    };
    for (const int evidence : {220, 140, 90}) {
        for (const int eventCount : {6, 3, 0}) {
            const auto text = compose(eventCount, evidence, int(lines.size()));
            if (text.size() < DiscordLimit) return text;
        }
    }
    for (int lineCount = int(lines.size()); lineCount >= 0; --lineCount) {
        const auto text = compose(0, 90, lineCount);
        if (text.size() < DiscordLimit) return text;
    }
    return clip(compose(0, 60, 0), DiscordLimit - 1);
}

} // namespace pgn::diagnostics
