#include "diagnostics/summary.h"
#include "diagnostics/system_inventory.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QRegularExpression>

#include <algorithm>

namespace pgn::diagnostics {
namespace {

constexpr qint64 minute = 60000, hour = 60 * minute;

qint64 timeOf(const QJsonValue& value)
{
    auto time = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    return time.isValid() ? time.toMSecsSinceEpoch() : 0;
}

QString clock(qint64 ms)
{
    return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString("yyyy-MM-dd HH:mm 'UTC'");
}

QString duration(qint64 ms)
{
    const auto minutes = qMax<qint64>(0, ms) / minute;
    if (minutes < 1) return QStringLiteral("%1 s").arg(qMax<qint64>(0, ms) / 1000);
    if (minutes < 60) return QStringLiteral("%1 min").arg(minutes);
    if (minutes < 48 * 60) return QStringLiteral("%1 h %2 min").arg(minutes / 60).arg(minutes % 60);
    return QStringLiteral("%1 days").arg(minutes / 1440);
}

QString sentence(QString text)
{
    text = text.trimmed();
    return text.isEmpty() || text.endsWith('.') ? text : text + '.';
}

QString startedSentence(QString text)
{
    if (!text.isEmpty()) text[0] = text[0].toUpper();
    return text;
}

class Reader {
public:
    Reader(const QJsonObject& report, const QJsonArray& history)
        : report(report), history(history), sample(report.value("sample").toObject()),
          context(report.value("context").toObject()), control(sample.value("mining_control").toObject()),
          ticket(sample.value("ticket").toObject()), miner(report.value("miner").toObject()),
          observer(report.value("observer").toObject()), nodes(report.value("nodes").toArray())
    {
        now = timeOf(report.value("generated"));
        if (!now) now = timeOf(sample.value("observed_utc"));
        started = timeOf(context.value("startup").toArray().first().toObject().value("observed_utc"));
        requested = control.value("desired_on").toBool();
        phase = ticket.value("phase").toString();
        const auto hardware = sample.value("hardware").toObject();
        for (const auto& value : hardware.value("devices").toArray()) {
            const auto load = value.toObject().value("utilization_percent");
            if (load.isDouble() && !hardware.value("stale").toBool()) gpuLoad = qMax(gpuLoad, load.toDouble());
        }
    }

    Findings run()
    {
        mining();
        minerErrors();
        chain();
        computer();
        reports();
        past();
        return std::move(result);
    }

    QJsonObject lastEvent(const QString& kind, const QString& field = {}, const QString& expected = {}) const
    {
        for (qsizetype index = history.size(); index-- > 0;) {
            const auto event = history[index].toObject();
            if (event.value("kind") != kind) continue;
            if (field.isEmpty() || event.value("d").toObject().value(field) == expected) return event;
        }
        return {};
    }

    const QJsonObject report;
    const QJsonArray history;
    const QJsonObject sample, context, control, ticket, miner, observer;
    const QJsonArray nodes;
    qint64 now = 0, started = 0;
    bool requested = false;
    QString phase;
    double gpuLoad = -1;

private:
    void problem(const QString& text) { result.problems.append(text); }
    void note(const QString& text) { result.notes.append(text); }

    // Since when nothing has been computed, zero when nobody saw it.
    qint64 idleSince() const
    {
        const auto gpu = lastEvent("gpu");
        if (gpu.value("d").toObject().value("state") == "idle") return timeOf(gpu.value("t"));
        const auto work = lastEvent("work");
        if (work.value("d").toObject().value("phase") == phase) return timeOf(work.value("t"));
        return 0;
    }

    QString minerMessage() const { return sample.value("live").toObject().value("miner_message").toString(); }

    static QString nodeName(const QJsonObject& node)
    {
        return QStringLiteral("%1 (%2)").arg(node.value("host").toString(), node.value("node").toString());
    }

    // Who can do something about it differs: only an error of the node itself
    // allows telling a tester that this computer is not the cause.
    enum class Cause { None, Node, Version, OtherServer, Certificate, NameNotFound, Unreachable };
    struct Trouble {
        Cause cause = Cause::None;
        QString text;
    };

    static Trouble nodeTrouble(const QJsonObject& node)
    {
        if (node.value("identity_matches") == QJsonValue(false))
            return {Cause::OtherServer, "is not the configured server (different key)"};
        const auto refusals = node.value("certificate_errors").toArray();
        if (!refusals.isEmpty() || node.value("certificate").toObject().value("valid_now") == QJsonValue(false))
            return {Cause::Certificate, QStringLiteral("has a security certificate that this computer does not accept (%1)")
                                            .arg(refusals.isEmpty() ? "not valid at the date of this computer" : refusals.first().toString())};
        if (!node.value("ok").toBool()) {
            const auto http = node.value("http_status").toInt();
            const auto reason = node.value("node_error").toString();
            const auto error = node.value("error").toString();
            if (http == 200) return {Cause::Version, "gives an unexpected answer"};
            if (http) return {http >= 500 || http == 429 ? Cause::Node : Cause::Version,
                              QStringLiteral("answers HTTP %1%2").arg(http).arg(reason.isEmpty() ? QString{} : " (" + reason + ")")};
            return {error.startsWith("name not found") ? Cause::NameNotFound : Cause::Unreachable,
                    QStringLiteral("cannot be reached (%1)").arg(error)};
        }
        if (node.value("same_network") == QJsonValue(false)) return {Cause::Version, "belongs to another network"};
        if (node.value("ready") == QJsonValue(false)) return {Cause::Node, "is still synchronising"};
        if (node.value("work_issuer_ready") == QJsonValue(false)) return {Cause::Node, "cannot issue tickets at the moment"};
        return {};
    }

    // Two blocks at the same height: the nodes do not follow the same chain.
    QString fork() const
    {
        const auto follows = [](const QJsonObject& node) {
            return node.value("ok").toBool() && node.value("same_network") != QJsonValue(false) &&
                   node.value("height").toInteger(-1) >= 0 && !node.value("head").toString().isEmpty();
        };
        for (qsizetype first = 0; first < nodes.size(); ++first) {
            for (qsizetype second = first + 1; second < nodes.size(); ++second) {
                const auto a = nodes[first].toObject(), b = nodes[second].toObject();
                if (!follows(a) || !follows(b) || a.value("height").toInteger() != b.value("height").toInteger() ||
                    a.value("head").toString() == b.value("head").toString()) continue;
                return QStringLiteral("The nodes are on different chains (fork): at height %1, node %2 has block %3 and node %4 has block %5.")
                    .arg(QString::number(a.value("height").toInteger()), nodeName(a), a.value("head").toString(), nodeName(b),
                         b.value("head").toString());
            }
        }
        return {};
    }

    // What the miner itself says about its requests for work. The status of a
    // node can be fine while that node refuses every ticket.
    struct Refusal {
        bool seen = false;
        int http = 0;
        QString node, request;
    };

    Refusal refusal() const
    {
        static const QRegularExpression answer("\\bHTTP (4\\d\\d|5\\d\\d)\\b");
        Refusal result;
        const auto failure = miner.value("last_failure").toObject();
        const auto at = timeOf(failure.value("recorded"));
        if (at && at >= started && now - at < 15 * minute) {
            const auto request = failure.value("node_request").toObject();
            const auto http = request.value("http_status").toInt();
            static const QStringList declined{"_RetryableWorkResponse", "WorkNotAssigned", "WorkPlanInactive"};
            if (http >= 400 || declined.contains(failure.value("type").toString()))
                result = {true, http >= 400 ? http : 0, request.value("node").toString(), request.value("request").toString()};
        }
        for (const auto& text : {minerMessage(), ticket.value("network_notice").toString()}) {
            const auto match = answer.match(text);
            if (!match.hasMatch() || result.http) continue;
            result.seen = true;
            result.http = match.captured(1).toInt();
        }
        return result;
    }

    // Why no work arrives, according to the miner and to the fresh test of the nodes.
    QString nodeVerdict(const Refusal& refused)
    {
        explained = true;
        QString refusalText;
        if (refused.seen) {
            refusalText = QStringLiteral("%1 refuses the miner's requests for work")
                              .arg(refused.node.isEmpty() ? QString("a node") : "node " + refused.node);
            QStringList details;
            if (refused.http) details << QStringLiteral("HTTP %1").arg(refused.http);
            if (!refused.request.isEmpty()) details << refused.request;
            if (!details.isEmpty()) refusalText += " (" + details.join(", ") + ')';
            refusalText += refused.http >= 400 && refused.http < 500 && refused.http != 429
                ? ". Check that Horizon is up to date, then send this report."
                : ". The problem is the issuing of tickets by the node: there is nothing to change on this computer.";
        }
        const auto split = fork();
        if (!split.isEmpty()) return refusalText.isEmpty() ? split : split + " The miner also says that " + refusalText;
        if (nodes.isEmpty())
            return refusalText.isEmpty() ? QString("The nodes were not tested, so the cause is not known.")
                                         : "The miner says that " + refusalText;
        QStringList troubles, healthy;
        QList<Cause> causes;
        for (const auto& value : nodes) {
            const auto node = value.toObject();
            const auto trouble = nodeTrouble(node);
            if (trouble.cause == Cause::None) {
                healthy.append(nodeName(node));
                continue;
            }
            troubles.append("node " + nodeName(node) + ' ' + trouble.text);
            causes.append(trouble.cause);
        }
        const auto only = [&causes](std::initializer_list<Cause> wanted) {
            return std::all_of(causes.cbegin(), causes.cend(), [&](Cause cause) {
                return std::find(wanted.begin(), wanted.end(), cause) != wanted.end();
            });
        };
        if (healthy.isEmpty()) {
            if (only({Cause::NameNotFound}))
                return "No node can be found by its name: check the Internet connection. " + sentence(troubles.join("; "));
            if (only({Cause::NameNotFound, Cause::Unreachable})) {
                const bool online = sample.value("network").toObject().value("peers").toInt() > 0;
                return "No node answers. " + sentence(troubles.join("; ")) +
                       (online ? " PGN Core is connected to other computers, so the Internet connection works: the node itself seems stopped."
                               : " Either the node is stopped, or this computer is offline: opening any web page tells which.");
            }
            auto text = "No node can give work right now: " + sentence(troubles.join("; "));
            if (only({Cause::Node})) text += " This is on the network side: there is nothing to change on this computer.";
            if (causes.contains(Cause::Certificate)) text += " Check the date and time of this computer.";
            if (causes.contains(Cause::Version)) text += " Check that Horizon is up to date: this version may not match the network.";
            return text;
        }
        const auto status = healthy.size() == 1 ? "node " + healthy.first() + " answers its status"
                                                : "nodes " + healthy.join(", ") + " answer their status";
        if (!refusalText.isEmpty())
            return (troubles.isEmpty() ? QString{} : sentence(troubles.join("; ")) + ' ') + status + ", but " + refusalText;
        if (!troubles.isEmpty())
            return QStringLiteral("%1; %2 (ticket issuing not tested). The miner may be waiting for the node that has a problem.")
                .arg(troubles.join("; "), status);
        return status + ", but the issuing of tickets was not tested: the cause is not known.";
    }

    void mining()
    {
        const auto stage = control.value("stage").toString();
        if (!sample.isEmpty() && !stage.isEmpty() && stage != "ready" && stage != "network" && stage != "monitor_only") {
            problem("Mining cannot start: " + sentence(control.value("detail").toString()));
            return;
        }
        const auto exit = lastEvent("miner_process", "event", "exited");
        const auto request = lastEvent("mining_request");
        const auto exitDetail = exit.value("d").toObject();
        const bool failedExit = exitDetail.value("code").toInt() != 0 || exitDetail.value("crashed").toBool();
        if (!requested) {
            // A program that ends badly after OFF was pressed did not stop by itself.
            if (failedExit && !exitDetail.value("asked_to_stop").toBool() && timeOf(exit.value("t")) > timeOf(request.value("t"))) {
                auto text = QStringLiteral("The mining program stopped by itself at %1 (%2 %3).")
                    .arg(clock(timeOf(exit.value("t"))), exitDetail.value("crashed").toBool() ? "crash" : "exit code")
                    .arg(exitDetail.value("code").toInt());
                const auto last = exitDetail.value("stderr").toString().trimmed().section('\n', -1).left(200);
                if (!last.isEmpty()) text += " Its last line: " + sentence(last);
                problem(text);
            } else if (!sample.isEmpty()) {
                QString text = "Mining is OFF";
                const auto by = request.value("d").toObject();
                if (by.value("on") == QJsonValue(false))
                    text += QStringLiteral(" since %1 (requested by: %2)").arg(clock(timeOf(request.value("t"))), by.value("by").toString());
                note(text + '.');
            }
            return;
        }
        const bool searching = phase == "Searching";
        if (searching && (gpuLoad < 0 || gpuLoad >= 5)) return;

        const auto refused = refusal();
        const bool busy = gpuLoad >= 20;
        if (busy && !refused.seen) {
            note(QStringLiteral("The GPU is busy (%1 %) while Horizon shows: %2. The display may be late, or another program is using the GPU.")
                     .arg(qRound(gpuLoad)).arg(phase.isEmpty() ? QString("no work") : phase));
            return;
        }
        const auto since = busy ? 0 : idleSince();
        if (since && now > since && now - since < minute) {
            note("The last work ended " + duration(now - since) + " ago. A short pause is normal between two pieces of work.");
            return;
        }
        QString text = "Mining is ON but ";
        if (busy) text += QStringLiteral("the miner receives no work (the GPU is busy at %1 %, maybe with another program)").arg(qRound(gpuLoad));
        else if (gpuLoad >= 5) text += QStringLiteral("the GPU is almost idle (%1 %)").arg(qRound(gpuLoad));
        else if (gpuLoad >= 0) text += QStringLiteral("the GPU is idle (%1 %)").arg(qRound(gpuLoad));
        else text += "Horizon shows no work being computed";
        if (since && now > since) text += " for " + duration(now - since);
        text += ". ";
        const auto number = ticket.value("ticket_number").toString();
        const bool audit = ticket.value("work_role") == "audit";
        if (searching) text += QStringLiteral("Horizon still shows ticket %1 as being computed. ").arg(number);
        else if (phase == "Report ready")
            text += QStringLiteral("The last work shown is the finished %1 %2; no new ticket or audit has started since. ")
                        .arg(audit ? "audit of ticket" : "ticket", number);
        else if (phase == "Waiting for a ticket") text += "The miner is waiting for a ticket. ";
        else if (!phase.isEmpty()) text += QStringLiteral("State shown: %1. ").arg(phase);
        const auto message = minerMessage();
        if (!message.isEmpty()) text += "The miner says: " + sentence(message) + ' ';
        problem(text + startedSentence(nodeVerdict(refused)));
    }

    void minerErrors()
    {
        auto failure = miner.value("last_failure").toObject();
        auto at = timeOf(failure.value("recorded"));
        if (failure.isEmpty()) {
            failure = context.value("last_light_worker_failure").toObject();
            at = timeOf(failure.value("recorded_utc"));
        }
        const auto type = failure.value("type").toString();
        if (type.isEmpty() || !at) return;
        QString meaning = "\"" + type + '"';
        if (type == "_RetryableWorkResponse") meaning += " (a node was temporarily unable to answer)";
        const auto request = failure.value("node_request").toObject();
        if (!request.isEmpty()) {
            meaning += ": node " + request.value("node").toString() + " answered";
            if (request.contains("http_status")) meaning += QStringLiteral(" HTTP %1").arg(request.value("http_status").toInt());
            if (request.contains("request")) meaning += " to " + request.value("request").toString();
        }
        const auto age = now - at;
        if (started && at < started)
            note(QStringLiteral("The stored miner error %1 dates from %2 earlier, before Horizon was started. "
                                "It is probably not the cause.").arg(meaning, duration(age)));
        else if (age < 15 * minute) problem(QStringLiteral("The miner reported the error %1 %2 ago.").arg(meaning, duration(age)));
        else note(QStringLiteral("The miner reported the error %1 %2 ago.").arg(meaning, duration(age)));
    }

    void chain()
    {
        const auto split = fork();
        if (!split.isEmpty() && !explained) problem(split);
        qint64 highest = -1;
        QList<qint64> offsets;
        for (const auto& value : nodes) highest = qMax(highest, value.toObject().value("height").toInteger(-1));
        for (const auto& value : nodes) {
            const auto node = value.toObject();
            const auto trouble = nodeTrouble(node);
            // While nothing is computed, the main finding already says it.
            if (trouble.cause != Cause::None && !explained) note("Node " + nodeName(node) + ' ' + trouble.text + '.');
            const auto height = node.value("height").toInteger(-1);
            if (height >= 0 && highest - height > 2)
                note(QStringLiteral("Node %1 is %2 blocks behind the others.").arg(nodeName(node)).arg(highest - height));
            const auto certificate = node.value("certificate").toObject();
            if (certificate.value("valid_now").toBool() && certificate.value("days_left").toInt(99) < 10)
                note(QStringLiteral("The security certificate of node %1 expires in %2 days.")
                         .arg(nodeName(node)).arg(certificate.value("days_left").toInt()));
            if (node.value("node_clock_ahead_s").isDouble()) offsets.append(node.value("node_clock_ahead_s").toInteger());
        }
        if (!offsets.isEmpty()) {
            std::sort(offsets.begin(), offsets.end());
            const auto offset = offsets[offsets.size() / 2];
            if (qAbs(offset) >= 15) {
                const auto text = QStringLiteral("The clock of this computer is %1 %2 compared with the nodes.")
                                      .arg(duration(qAbs(offset) * 1000), offset > 0 ? "late" : "early");
                if (qAbs(offset) >= 120) problem(text);
                else note(text);
            }
        }
        const auto since = timeOf(observer.value("chain_height_since"));
        if (since && now - since >= 45 * minute)
            note(QStringLiteral("The chain has not moved for %1 (height %2).")
                     .arg(duration(now - since)).arg(observer.value("chain_height").toInteger()));
        if (report.value("role") != "Full Node") return;
        const auto network = sample.value("network").toObject();
        const auto core = network.value("core_state").toString();
        if (core == "stopped") problem("PGN Core is not running on this computer.");
        else if (core == "rpc_unavailable" || core == "rejected") problem("PGN Core on this computer does not answer Horizon.");
        else if (network.value("peers").isDouble() && network.value("peers").toInt() == 0)
            problem("PGN Core is not connected to any other computer.");
        else if (network.value("synchronizing").toBool()) note("PGN Core is still synchronising.");
    }

    void computer()
    {
        double lowest = 1e9;
        for (const auto& value : report.value("disks").toArray()) lowest = qMin(lowest, value.toObject().value("free_gb").toDouble(1e9));
        const auto text = QStringLiteral("Only %1 GB of disk space is free.").arg(lowest, 0, 'f', 1);
        if (lowest < 1) problem(text);
        else if (lowest < 5) note(text);
        const auto memory = report.value("system").toObject().value("memory").toObject();
        if (memory.contains("commit_free_mb") && memory.value("commit_free_mb").toInteger() < 1024)
            note("The computer is almost out of memory.");
        QString lastDriver, lastCrash;
        int drivers = 0, crashes = 0;
        bool lostDisk = false;
        for (const auto& value : report.value("incidents").toArray()) {
            const auto incident = value.toObject();
            const auto source = incident.value("source").toString();
            const auto detail = incident.value("detail").toString();
            // In-page errors: Windows could not read the program it was running.
            lostDisk |= detail.contains("c0000006") || detail.contains("0xc000026e");
            if (source == "Display" || source == "nvlddmkm") {
                if (!drivers++) lastDriver = incident.value("utc").toString();
            } else if (source == "Application Error" && incident.value("id").toInt() == 1000 &&
                       pgnProgram(detail.section(" | ", 0, 0))) {
                if (!crashes++) lastCrash = detail.section(" | ", 0, 0) + " at " + incident.value("utc").toString();
            }
        }
        if (drivers) note(QStringLiteral("Windows recorded %1 graphics driver incident(s) in two days, the last one at %2.").arg(drivers).arg(lastDriver));
        if (crashes) note(QStringLiteral("Windows recorded %1 crash(es) of PGN programs in two days, the last one: %2.%3").arg(crashes).arg(lastCrash)
                              .arg(lostDisk ? " At least one happened because the disk holding the program stopped answering." : ""));
    }

    void reports()
    {
        int listed = 0;
        for (const auto& value : miner.value("pending_reports").toArray()) {
            const auto row = value.toObject();
            const auto age = row.value("age_min").toInteger();
            if (age < 30 || ++listed > 5) continue;
            note(QStringLiteral("Your report for ticket %1 is %2 old and not final: %3; missing: %4.")
                     .arg(row.value("ticket").toString(), duration(age * minute), row.value("stage").toString(),
                          row.value("missing").toString()));
        }
        const auto waiting = miner.value("audits_waiting_for_delivery").toArray().size();
        if (waiting) note(QStringLiteral("%1 finished audit(s) wait to be delivered to a node.").arg(waiting));
    }

    void past()
    {
        int idle = 0;
        for (const auto& value : history) {
            const auto event = value.toObject();
            const auto at = timeOf(event.value("t"));
            const auto kind = event.value("kind").toString();
            const auto detail = event.value("d").toObject();
            if (now - at > 24 * hour) continue;
            if (kind == "gpu" && detail.value("state") == "idle") ++idle;
            else if (kind == "previous_session_crashed")
                note(QStringLiteral("Horizon crashed at %1: %2.").arg(detail.value("crash_utc").toString(), detail.value("detail").toString()));
            else if (kind == "previous_session_not_closed")
                note("Horizon or the computer stopped abruptly; the last sign of life was at " + detail.value("last_event_utc").toString() + '.');
            if (now - at > 2 * hour) continue;
            if (kind == "resumed_from_sleep")
                note(QStringLiteral("The computer woke up at %1 after sleeping %2.").arg(clock(at), duration(detail.value("slept_s").toInteger() * 1000)));
            else if (kind == "clock_changed")
                note(QStringLiteral("The computer clock jumped by %1 s at %2.").arg(detail.value("by_s").toInteger()).arg(clock(at)));
            else if (kind == "interface_frozen")
                note(QStringLiteral("Horizon was frozen for %1 at %2.").arg(duration(detail.value("for_s").toInteger() * 1000), clock(at)));
        }
        if (idle > 1) note(QStringLiteral("The GPU stopped %1 times in the last 24 hours while mining was ON.").arg(idle));
        const auto recorder = report.value("recorder").toObject();
        if (recorder.value("write_failures").toInteger() > 0)
            note("The history could not always be saved: " + sentence(recorder.value("last_error").toString()));
        result.notes.removeDuplicates();
    }

    Findings result;
    bool explained = false;  // The main finding already describes the nodes.
};

QString eventLine(const QJsonObject& event)
{
    QStringList details;
    const auto detail = event.value("d").toObject();
    for (auto item = detail.begin(); item != detail.end(); ++item) {
        const auto value = item.value();
        const auto text = value.isArray() ? value.toVariant().toStringList().join("; ")
                          : value.isObject() ? QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact))
                                             : value.toVariant().toString();
        if (!text.isEmpty()) details.append(item.key() + '=' + text.simplified().left(120));
    }
    return QStringLiteral("  %1  %2  %3").arg(event.value("t").toString().left(19).replace('T', ' '),
                                              event.value("kind").toString(), details.join(", "));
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
    for (const auto& value : reader.miner.value("pending_reports").toArray()) {
        const auto row = value.toObject();
        lines << QStringLiteral("  Pending report: ticket %1, %2, missing: %3, %4 old").arg(row.value("ticket").toString(),
            row.value("stage").toString(), row.value("missing").toString(), duration(row.value("age_min").toInteger() * minute));
    }

    QStringList events;
    for (qsizetype index = history.size(); index-- > 0 && events.size() < 40;) {
        const auto event = history[index].toObject();
        if (event.value("kind") != "heartbeat") events.prepend(eventLine(event));
    }
    lines << "" << "LAST EVENTS (UTC, all of them in history.jsonl)";
    if (events.isEmpty()) lines << "  None recorded.";
    lines += events;
    return lines.join("\r\n") + "\r\n";
}

} // namespace pgn::diagnostics
