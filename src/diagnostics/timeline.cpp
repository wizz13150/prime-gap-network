#include "diagnostics/timeline.h"
#include "diagnostics/redaction.h"

#include <QDateTime>
#include <QHash>
#include <QJsonDocument>
#include <QLocale>
#include <QStringList>

namespace pgn::diagnostics {
namespace {

using Tone = TimelineTone;

QString number(qint64 value)
{
    return QLocale(QLocale::English).toString(value).replace(',', ' ');
}

QString duration(qint64 seconds)
{
    if (seconds < 90) return QStringLiteral("%1 s").arg(seconds);
    if (seconds < 90 * 60) return QStringLiteral("%1 min").arg((seconds + 30) / 60);
    if (seconds < 48 * 3600) return QStringLiteral("%1 h %2 min").arg(seconds / 3600).arg(seconds % 3600 / 60);
    return QStringLiteral("%1 days").arg(seconds / 86400);
}

QString text(const QJsonObject& d, const char* key)
{
    const auto value = d.value(QLatin1String(key));
    if (value.isString()) return value.toString().simplified();
    if (value.isDouble()) return QString::number(value.toDouble());
    if (value.isBool()) return value.toBool() ? QStringLiteral("yes") : QStringLiteral("no");
    return {};
}

bool bad(const QString& word)
{
    static const QStringList words{"error", "fail", "crash", "refus", "stopp", "lost", "exit", "denied", "unavailable", "timeout"};
    for (const auto& w : words)
        if (word.contains(w, Qt::CaseInsensitive)) return true;
    return false;
}

struct Said {
    CheckGroup group;
    Tone tone;
    QString sentence;
};

Said say(const QString& kind, const QJsonObject& d)
{
    using G = CheckGroup;
    const auto with = [](const QString& base, const QString& extra) { return extra.isEmpty() ? base : base + QStringLiteral(" · ") + extra; };

    if (kind == "mining") {
        const bool on = d.value("requested").toBool();
        const auto error = text(d, "stream_error");
        auto s = with(on ? QStringLiteral("Mining ON") : QStringLiteral("Mining OFF"), text(d, "stage"));
        if (!error.isEmpty()) return {G::Engine, Tone::Problem, s + QStringLiteral(" · error: ") + error};
        return {G::Engine, Tone::Normal, with(s, text(d, "stream_notice").isEmpty() ? text(d, "detail") : text(d, "stream_notice"))};
    }
    if (kind == "work") {
        const auto ticket = text(d, "ticket_number");
        auto s = ticket.isEmpty() ? QStringLiteral("Work: ") + text(d, "phase") : QStringLiteral("Ticket %1: %2").arg(ticket, text(d, "phase"));
        return {G::Engine, Tone::Normal, with(s, text(d, "role"))};
    }
    if (kind == "mining_request")
        return {G::Engine, Tone::Normal, QStringLiteral("Mining %1 was asked · by %2").arg(d.value("on").toBool() ? "ON" : "OFF", text(d, "by"))};
    if (kind == "mining_request_refused")
        return {G::Engine, Tone::Problem, with(QStringLiteral("Mining ON was refused · by ") + text(d, "by"),
                                               text(d, "reason").isEmpty() ? QString{} : QStringLiteral("reason: ") + text(d, "reason"))};
    if (kind == "mining_request_marker_error")
        return {G::Engine, Tone::Watch, QStringLiteral("The mining choice could not be saved · ") + text(d, "error")};
    if (kind == "mining_resume_after_interruption") return {G::Engine, Tone::Normal, QStringLiteral("Mining resumed after an interruption")};
    if (kind == "miner_process") {
        const auto event = text(d, "event");
        return {G::Engine, bad(event) ? Tone::Problem : Tone::Normal, QStringLiteral("Mining program: ") + event};
    }
    if (kind == "miner_message" || kind == "miner_report") {
        const auto message = text(d, "message");
        if (message == QStringLiteral("Gold report paid in a block · kept in case the chain reorganizes"))
            return {G::Tickets, Tone::Normal, message};
        if (message == QStringLiteral("Gold payment left the active chain · report waiting again"))
            return {G::Tickets, Tone::Watch, message};
        if (kind == "miner_message")
            return {G::Engine, bad(message) ? Tone::Watch : Tone::Normal, QStringLiteral("The engine said: ") + message};
        const auto status = d.value("http_status").toInt();
        auto s = with(QStringLiteral("The engine reported: ") + text(d, "phase"), message.left(120));
        if (status) s += QStringLiteral(" (HTTP %1)").arg(status);
        return {G::Engine, status >= 400 ? Tone::Watch : Tone::Normal, s};
    }
    if (kind == "miner_failure")
        return {G::Engine, Tone::Problem, with(QStringLiteral("The engine wrote a failure: ") + text(d, "type"), text(d, "recorded"))};
    if (kind == "progress_stalled")
        return {G::Engine, Tone::Watch, QStringLiteral("Ticket %1 made no progress for a while (positions %2 of %3)")
                                            .arg(text(d, "ticket_number"), text(d, "positions"), text(d, "positions_total"))};
    if (kind == "progress_resumed")
        return {G::Engine, Tone::Normal, QStringLiteral("Progress resumed after ") + duration(d.value("after_s").toInteger())};
    if (kind == "rate") {
        auto s = QStringLiteral("Speed %1 positions/s").arg(number(qint64(d.value("rate").toDouble())));
        if (d.contains("was")) s += QStringLiteral(" (was %1)").arg(number(qint64(d.value("was").toDouble())));
        return {G::Engine, Tone::Normal, s};
    }
    if (kind == "cpu_miner") {
        const auto error = text(d, "error");
        return {G::Engine, error.isEmpty() ? Tone::Normal : Tone::Watch,
                with(QStringLiteral("CPU miner %1: %2").arg(text(d, "device_id"), text(d, "state")), error)};
    }
    if (kind == "miner_pending")
        return {G::Tickets, Tone::Normal, QStringLiteral("Report and receipt files seen: %1 · audits to deliver: %2")
                                              .arg(d.value("reports").toArray().size()).arg(d.value("audits_to_deliver").toInteger())};

    if (kind == "gpu") {
        const auto device = text(d, "device");
        if (text(d, "state") == "idle")
            return {G::Gpu, Tone::Watch, QStringLiteral("%1 went idle (%2 %) while mining was ON").arg(device, text(d, "percent"))};
        return {G::Gpu, Tone::Normal, QStringLiteral("%1 is computing (%2 %)").arg(device, text(d, "percent"))};
    }
    if (kind == "gpu_limit") {
        const auto limit = text(d, "limit");
        const auto device = text(d, "device");
        if (limit.isEmpty() || !limit.compare("none", Qt::CaseInsensitive)) return {G::Gpu, Tone::Normal, device + QStringLiteral(" runs normally")};
        if (limit == "THERMAL") return {G::Gpu, Tone::Watch, device + QStringLiteral(" is slowed by heat")};
        if (limit == "POWER/CURRENT") return {G::Gpu, Tone::Normal, device + QStringLiteral(" is at its power limit")};  // where a working card usually is
        if (limit == "HARDWARE") return {G::Gpu, Tone::Watch, device + QStringLiteral(" is slowed by its hardware")};
        return {G::Gpu, Tone::Watch, QStringLiteral("%1 is limited: %2").arg(device, limit)};
    }
    if (kind == "gpu_list") {
        QStringList names;
        for (const auto& name : d.value("devices").toArray()) names << name.toString();
        return {G::Gpu, Tone::Normal, names.isEmpty() ? QStringLiteral("No graphics card seen") : QStringLiteral("Graphics cards: ") + names.join(", ")};
    }

    if (kind == "chain_height") {
        const auto height = d.value("height").toInteger();
        if (d.contains("went_back_from"))
            return {G::Chain, Tone::Watch, QStringLiteral("The chain went back from %1 to %2").arg(number(d.value("went_back_from").toInteger()), number(height))};
        auto s = QStringLiteral("Chain height %1").arg(number(height));
        if (d.contains("after_s")) s += QStringLiteral(" (after %1)").arg(duration(d.value("after_s").toInteger()));
        return {G::Chain, Tone::Normal, s};
    }
    if (kind == "chain_not_moving")
        return {G::Chain, Tone::Watch, QStringLiteral("The chain has not moved for %1 min (height %2)")
                                           .arg(d.value("for_min").toInteger()).arg(number(d.value("height").toInteger()))};
    if (kind == "core") {
        const auto state = text(d, "core_state");
        auto s = state == "ready" ? QStringLiteral("PGN Core answers") : state == "rpc_unavailable" ? QStringLiteral("PGN Core does not answer for now")
               : state == "starting" || state == "warming_up" ? QStringLiteral("PGN Core is starting") : state == "stopped" ? QStringLiteral("PGN Core stopped")
               : QStringLiteral("PGN Core: ") + (state.isEmpty() ? QStringLiteral("state changed") : QString(state).replace('_', ' '));
        if (d.contains("peers")) s += QStringLiteral(" · %1 connection(s)").arg(d.value("peers").toInt());
        if (d.value("initial_block_download").toBool() || d.value("synchronizing").toBool()) s += QStringLiteral(" · catching up");
        return {G::Chain, bad(text(d, "core_state")) || (d.contains("peers") && d.value("peers").toInt() == 0) ? Tone::Watch : Tone::Normal, s};
    }

    if (kind == "network") {
        const auto issue = text(d, "issue");
        return {G::Network, issue.isEmpty() ? Tone::Normal : Tone::Watch, with(QStringLiteral("Network: ") + text(d, "state"), issue)};
    }
    if (kind == "node") {
        const auto name = text(d, "host").isEmpty() ? text(d, "node") : text(d, "host");
        if (!d.value("ok").toBool()) {
            const auto status = d.value("http_status").toInt();
            const auto why = status ? QStringLiteral("HTTP %1").arg(status) : text(d, "error");
            return {G::Network, Tone::Problem, with(QStringLiteral("Node %1 does not answer").arg(name), why)};
        }
        auto s = QStringLiteral("Node %1 answers").arg(name);
        if (d.contains("speed")) s += QStringLiteral(" (%1)").arg(text(d, "speed"));
        if (d.value("identity_matches") == QJsonValue(false)) return {G::Network, Tone::Problem, s + QStringLiteral(" · not the expected key")};
        if (d.value("same_network") == QJsonValue(false)) return {G::Network, Tone::Problem, s + QStringLiteral(" · another network")};
        return {G::Network, text(d, "speed").contains("slow") ? Tone::Watch : Tone::Normal, s};
    }
    if (kind == "nodes_agree") {
        if (d.value("same_chain") == QJsonValue(false)) return {G::Network, Tone::Problem, QStringLiteral("The nodes follow different chains")};
        if (d.value("same_height") == QJsonValue(false)) return {G::Network, Tone::Watch, QStringLiteral("The nodes are more than one block apart")};
        return {G::Network, Tone::Normal, QStringLiteral("The nodes agree")};
    }
    if (kind == "own_gateway")
        return {G::Network, bad(text(d, "own_gateway")) ? Tone::Watch : Tone::Normal,
                QStringLiteral("This node's gateway: ") + text(d, "own_gateway").replace('_', ' ')};

    if (kind == "software_versions") {
        QStringList versions;
        for (auto item = d.begin(); item != d.end(); ++item)
            if (item.key() != "previous_lasted_s") versions << item.key() + ' ' + item.value().toVariant().toString();
        return {G::Updater, Tone::Normal, QStringLiteral("Versions: ") + versions.join(", ")};
    }
    if (kind == "update") {
        if (const auto action = text(d, "action"), event = text(d, "event"); !action.isEmpty() && !event.isEmpty()) {
            const auto s = with(QStringLiteral("Update %1: %2").arg(QString(action).replace('_', ' '), QString(event).replace('_', ' ')), text(d, "reason").replace('_', ' '));
            return {G::Updater, bad(s) ? Tone::Watch : Tone::Normal, s};
        }
        QStringList parts;
        for (auto item = d.begin(); item != d.end() && parts.size() < 3; ++item)
            if (!item.value().isObject() && !item.value().isArray() && item.key() != "previous_lasted_s" && item.key() != "observed_utc")
                parts << item.key() + ": " + item.value().toVariant().toString();
        return {G::Updater, bad(parts.join(' ')) ? Tone::Watch : Tone::Normal, QStringLiteral("Updater · ") + parts.join(", ")};
    }

    if (kind == "resumed_from_sleep")
        return {G::System, Tone::Normal, QStringLiteral("The computer woke up after sleeping ") + duration(d.value("slept_s").toInteger())};
    if (kind == "clock_changed")
        return {G::System, Tone::Watch, QStringLiteral("The computer clock jumped by %1 s").arg(d.value("by_s").toInteger())};
    if (kind == "interface_frozen")
        return {G::System, Tone::Watch, QStringLiteral("Horizon was frozen for ") + duration(d.value("for_s").toInteger())};
    if (kind == "interface_wait")
        return {G::System, Tone::Normal, QStringLiteral("The window took %1 s to answer").arg(double(d.value("longest_ms").toInteger()) / 1000, 0, 'f', 1)};
    if (kind == "disk_space")
        return {G::System, d.value("free_gb").toDouble() < 5 ? Tone::Watch : Tone::Normal,
                QStringLiteral("Free space %1 GB").arg(d.value("free_gb").toDouble(), 0, 'f', 1)};
    if (kind == "session_start") return {G::System, Tone::Normal, QStringLiteral("Horizon started")};
    if (kind == "open_again_after_windows_restart")
        return {G::System, Tone::Normal, d.value("asked").toBool() ? QStringLiteral("Horizon opens again by itself after a Windows update")
                                                                   : QStringLiteral("Horizon stays closed after a Windows update")};
    if (kind == "session_end") return {G::System, Tone::Normal, QStringLiteral("Horizon closed normally")};
    if (kind == "startup") return {G::System, Tone::Normal, QStringLiteral("Horizon finished starting")};
    if (kind == "first_run") return {G::System, Tone::Normal, with(QStringLiteral("First start"), text(d, "outcome"))};
    if (kind == "previous_session_crashed") return {G::System, Tone::Problem, with(QStringLiteral("Horizon crashed"), text(d, "detail").left(160))};
    if (kind == "previous_session_not_closed")
        return {G::System, Tone::Watch, QStringLiteral("Horizon or the computer stopped abruptly; last sign of life ") + text(d, "last_event_utc")};
    if (kind == "application") {
        if (d.value("closing_for_update").toBool()) return {G::System, Tone::Normal, QStringLiteral("Horizon closes for an update")};
        if (d.value("closing").toBool()) return {G::System, Tone::Normal, QStringLiteral("Horizon is closing")};
        if (!d.value("window").toBool(true)) return {G::System, Tone::Normal, QStringLiteral("Horizon runs without a window")};
        return {G::System, Tone::Normal, d.value("minimized").toBool() ? QStringLiteral("Window minimized") : QStringLiteral("Window shown")};
    }
    if (kind == "application_message") {
        const int level = d.value("level").toInt();  // Qt: 0 debug, 1 warning, 2 critical, 3 fatal, 4 info.
        return {G::System, level == 2 || level == 3 ? Tone::Problem : level == 1 ? Tone::Watch : Tone::Normal,
                QStringLiteral("Horizon said: ") + text(d, "text").left(160)};
    }
    if (kind == "checks") {
        const auto problems = d.value("problem").toInt(), watch = d.value("watch").toInt();
        return {G::System, problems ? Tone::Problem : watch ? Tone::Watch : Tone::Normal,
                QStringLiteral("Checks: %1 problem(s), %2 to watch, %3 OK").arg(problems).arg(watch).arg(d.value("ok").toInt())};
    }

    // A card is named by the start of its serial number: enough to tell two cards apart, and the line stays short.
    const auto card = [](QString id) { return QStringLiteral("card ") + (id.startsWith("GPU-") ? id.mid(4, 8) : id); };
    if (kind == "remote_order") {
        const auto from = text(d, "from"), reason = text(d, "reason");
        const auto order = QStringLiteral("%1 asked %2 to %3").arg(from.isEmpty() ? QStringLiteral("Another of your computers") : from,
                                                                  card(text(d, "device")), text(d, "action"));
        return d.value("done").toBool() ? Said{G::Engine, Tone::Normal, order + QStringLiteral(": done")}
                                        : Said{G::Engine, Tone::Watch, with(order + QStringLiteral(": not done"), reason)};
    }
    if (kind == "command_line") {
        const auto action = text(d, "action");
        const auto order = action == "quit" ? QStringLiteral("The command line asked Horizon to close")
            : action == "backup" ? QStringLiteral("The command line asked for a wallet backup")
            : action == "link" ? QStringLiteral("The command line asked the linked computers: ") + (QHash<QString, QString>{{"add", "show a code"}, {"join", "use a code"}, {"compared", "the numbers were compared"},
                  {"allow", "change what one may do here"}, {"remove", "unlink one"}, {"off", "refuse every remote access"}, {"on", "allow remote access again"}}.value(text(d, "wish"), QStringLiteral("something unknown")))
            : action == "update" ? QStringLiteral("The command line asked for the update")
            : action == "corpus" ? text(d, "wish") == "on" ? QStringLiteral("The command line turned the extra corpus on") : QStringLiteral("The command line turned the extra corpus off")
            : QStringLiteral("The command line asked %1 to %2").arg(card(text(d, "device")), action == "start" ? QStringLiteral("start") : QStringLiteral("stop after its ticket"));
        return d.value("done").toBool() ? Said{G::Engine, Tone::Normal, order} : Said{G::Engine, Tone::Watch, with(order + QStringLiteral(": not done"), text(d, "reason"))};
    }
    if (kind == "remote_devices_problem")
        return {G::System, Tone::Watch, with(QStringLiteral("Your other computers could not be read"), text(d, "reason"))};
    if (kind == "mining_card_stopped") return {G::Engine, Tone::Normal, QStringLiteral("Mining stopped on ") + card(text(d, "device"))};
    if (kind == "mining_drain_requested")
        return {G::Engine, Tone::Normal, QStringLiteral("Stop asked on %1: it finishes its ticket first").arg(card(text(d, "device")))};
    if (kind == "mining_card_resumed") {
        const auto reason = text(d, "reason");
        return reason.isEmpty() ? Said{G::Engine, Tone::Normal, QStringLiteral("Mining started again on ") + card(text(d, "device"))}
                                : Said{G::Engine, Tone::Watch, with(QStringLiteral("Mining could not start again on ") + card(text(d, "device")), reason)};
    }
    if (kind == "mining_gpu_switch")
        return {G::Engine, Tone::Normal, QStringLiteral("Mining moves from %1 to %2").arg(card(text(d, "from")), card(text(d, "to")))};
    if (kind == "mining_gpu_switch_cancelled")
        return {G::Engine, Tone::Normal, QStringLiteral("The move to %1 was cancelled").arg(card(text(d, "to")))};
    if (kind == "mining_gpu_switch_refused")
        return {G::Engine, Tone::Watch, QStringLiteral("The move to %1 was refused: back to %2").arg(card(text(d, "to")), card(text(d, "back_to")))};
    if (kind == "mining_resume_at_opening") return {G::Engine, Tone::Normal, QStringLiteral("Mining starts again as it was before Horizon closed")};
    if (kind == "mining_opening_state_error")
        return {G::Engine, Tone::Watch, with(QStringLiteral("What was mining before could not be read"), text(d, "error"))};
    if (kind == "miner_card_process") return {G::Engine, Tone::Normal, QStringLiteral("The program of a card reported its state")};
    if (kind == "public_name" || kind == "profile_binding") {
        const auto state = text(d, "state"), detail = text(d, "detail");
        const auto subject = kind == "public_name" ? QStringLiteral("Public name") : QStringLiteral("Link between your profile and your miner");
        if (state == "unnamed") return {G::System, Tone::Normal, QStringLiteral("No public name chosen yet")};
        if (state == "name_taken") return {G::System, Tone::Watch, with(QStringLiteral("This public name is already taken"), detail)};
        return {G::System, Tone::Normal, subject + QStringLiteral(": ") + QString(state).replace('_', ' ')};
    }
    auto words = QString(kind).replace('_', ' ');  // never the name a program gives it
    if (!words.isEmpty()) words[0] = words[0].toUpper();
    return {G::System, Tone::Normal, words};
}

// Each fact is shortened on its own: a record cut anywhere is no record any more, and the Timeline showed it as raw code.
QJsonValue shortened(const QJsonValue& value)
{
    if (value.isString()) {
        const auto text = value.toString();
        return text.size() > 200 ? text.left(199) + QStringLiteral("…") : text;
    }
    if (value.isArray()) {
        QJsonArray items;
        for (const auto& item : value.toArray()) {
            if (items.size() == 12) { items.append(QStringLiteral("…")); break; }
            items.append(shortened(item));
        }
        return items;
    }
    if (!value.isObject()) return value;
    auto facts = value.toObject();
    for (auto i = facts.begin(); i != facts.end(); ++i) i.value() = shortened(i.value());
    return facts;
}

QString cleanDetail(const QJsonObject& d)
{
    if (d.isEmpty()) return {};
    auto facts = shortened(sharedRedactor().object(d)).toObject();
    auto text = QJsonDocument(facts).toJson(QJsonDocument::Compact);
    for (int left = 1; text.size() > 4000 && !facts.isEmpty(); ++left) {
        facts.erase(--facts.end());
        auto told = facts;  // what is missing is said, never silent: the ZIP report holds the exact history
        told.insert(QStringLiteral("not_shown"), QStringLiteral("%1 more fact(s), in the ZIP report").arg(left));
        text = QJsonDocument(told).toJson(QJsonDocument::Compact);
    }
    return QString::fromUtf8(text);
}

// Which track an event belongs to: 0 Core, 1 Mining, 2 Nodes, -1 none.
int trackOf(CheckGroup group)
{
    switch (group) {
    case CheckGroup::Chain: return 0;
    case CheckGroup::Engine:
    case CheckGroup::Gpu: return 1;
    case CheckGroup::Network: return 2;
    default: return -1;
    }
}

// A state that lasts until the same channel says something else ("node a.example", "the chain", "progress");
// empty for a one-off event, which counts only in its own slice.
QString channelOf(const QString& kind, const QJsonObject& d)
{
    if (kind == "node") return kind + ':' + d.value("host").toString() + d.value("node").toString();
    if (kind == "gpu" || kind == "gpu_limit") return kind + ':' + d.value("device").toString();
    if (kind == "chain_height" || kind == "chain_not_moving") return QStringLiteral("chain");
    if (kind == "progress_stalled" || kind == "progress_resumed") return QStringLiteral("progress");
    if (kind == "cpu_miner") return kind + ':' + d.value("device_id").toString();
    static const QStringList lasting{"mining", "work", "core", "network", "nodes_agree", "own_gateway", "miner_failure"};
    return lasting.contains(kind) ? kind : QString{};
}

} // namespace

TimelineEntry timelineEntry(const QJsonObject& event)
{
    TimelineEntry entry;
    entry.kind = event.value("kind").toString();
    entry.atMs = QDateTime::fromString(event.value("t").toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
    const auto d = event.value("d").toObject();
    const auto said = say(entry.kind, d);
    entry.group = said.group;
    entry.tone = said.tone;
    entry.sentence = sharedRedactor().text(said.sentence);
    entry.detail = cleanDetail(d);
    return entry;
}

QList<TimelineEntry> timeline(const QJsonArray& history, int limit)
{
    QList<TimelineEntry> result;
    for (qsizetype i = history.size(); i-- > 0 && result.size() < limit;) {
        const auto event = history[i].toObject();
        if (silentInHistory(event.value("kind").toString())) continue;
        result << timelineEntry(event);
    }
    return result;
}

TimelineTracks timelineTracks(const QJsonArray& history, qint64 nowMs, qint64 spanMs, int slices)
{
    TimelineTracks tracks;
    tracks.core = tracks.mining = tracks.nodes = QList<int>(slices, -1);
    QList<int>* track[3] = {&tracks.core, &tracks.mining, &tracks.nodes};
    const auto start = nowMs - spanMs;
    QHash<QString, int> lasting[3];  // channel -> tone, carried from slice to slice
    QList<bool> seen(slices, false);   // Horizon was observing: anything recorded, a heartbeat included
    QList<int> worst[3] = {QList<int>(slices, 0), QList<int>(slices, 0), QList<int>(slices, 0)};
    int previous = -1;
    const auto carry = [&](int upTo) {
        // Lasting states fill every slice from the last event up to this one.
        for (int s = qMax(0, previous); s <= upTo && s < slices; ++s)
            for (int k = 0; k < 3; ++k)
                for (const auto tone : std::as_const(lasting[k])) worst[k][s] = qMax(worst[k][s], tone);
    };
    for (const auto& value : history) {
        const auto event = value.toObject();
        const auto at = QDateTime::fromString(event.value("t").toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
        if (at > nowMs) continue;
        const auto kind = event.value("kind").toString();
        const int slot = at < start ? -1 : qBound(0, int((at - start) * slices / spanMs), slices - 1);
        if (slot >= 0) {
            carry(slot);
            previous = slot;
            seen[slot] = true;
        }
        if (silentInHistory(kind)) continue;
        const auto entry = timelineEntry(event);
        const auto k = trackOf(entry.group);
        if (k < 0) continue;
        const auto channel = channelOf(kind, event.value("d").toObject());
        if (!channel.isEmpty()) lasting[k].insert(channel, int(entry.tone));
        if (slot >= 0) worst[k][slot] = qMax(worst[k][slot], int(entry.tone));
    }
    for (int s = 0; s < slices; ++s) {
        if (!seen[s]) continue;
        for (int k = 0; k < 3; ++k) (*track[k])[s] = worst[k][s];
    }
    return tracks;
}

} // namespace pgn::diagnostics
