#include "diagnostics/flight_observer.h"
#include "diagnostics/system_inventory.h"

#include <QDateTime>
#include <QRegularExpression>

namespace pgn::diagnostics {
namespace {

constexpr qint64 minute = 60000;
constexpr qint64 chainStallMs = 45 * minute;
constexpr qint64 progressStallMs = 2 * minute;
constexpr qint64 heartbeatMs = 5 * minute;
constexpr qint64 limitOverMs = 2 * minute;

QJsonObject picked(const QJsonObject& source, std::initializer_list<const char*> keys)
{
    QJsonObject result;
    for (const auto* key : keys) {
        const auto value = source.value(key);
        if (!value.isUndefined() && !value.isNull() && value != QJsonValue(QString{})) result.insert(key, value);
    }
    return result;
}

double rateOf(const QJsonObject& ticket)
{
    return ticket.value("average_rate").toDouble(ticket.value("speed_rate").toDouble());
}

QJsonValue utcOrNull(qint64 ms)
{
    return ms > 0 ? QJsonValue(QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODate)) : QJsonValue{};
}

} // namespace

bool FlightObserver::idleWhileRequested() const
{
    if (!requested_) return false;
    for (const auto& gpu : gpus_)
        if (gpu.busy) return false;
    return true;
}

void FlightObserver::observe(const QJsonObject& sample, qint64 nowMs)
{
    if (!firstSeen_) firstSeen_ = nowMs;
    const auto control = sample.value("mining_control").toObject();
    const auto ticket = sample.value("ticket").toObject();
    const auto network = sample.value("network").toObject();
    const auto live = sample.value("live").toObject();

    const bool requested = control.value("desired_on").toBool();
    if (requested != requested_) requestedSince_ = nowMs;
    requested_ = requested;
    auto mining = picked(control, {"stage", "stream_error", "stream_notice"});
    mining.insert("requested", requested);
    // Once prepared, this text no longer follows the work: the phase does.
    if (control.value("stage") != "ready" && control.value("stage") != "network") mining.insert("detail", control.value("detail"));
    recorder_.transition("mining", mining);

    phase_ = ticket.value("phase").toString();
    if (phase_ == "Searching") lastComputing_ = nowMs;
    const auto role = ticket.value("work_role").toString();
    auto work = picked(ticket, {"phase", "ticket_number"});
    if (!role.isEmpty()) work.insert("role", role);
    if (!work.isEmpty()) recorder_.transition("work", work);

    const auto message = live.value("miner_message").toString();
    if (!message.isEmpty()) recorder_.transition("miner_message", {{"message", message}});
    const auto gateway = live.value("own_gateway").toString();
    if (!gateway.isEmpty()) recorder_.transition("own_gateway", picked(live, {"own_gateway", "own_gateway_exit"}));

    QJsonObject versions;
    for (const auto& value : sample.value("software").toObject().value("components").toArray()) {
        const auto component = value.toObject();
        versions.insert(component.value("id").toString(), component.value("version"));
    }
    if (!versions.isEmpty()) recorder_.transition("software_versions", versions);
    for (const auto& value : sample.value("cpu").toArray()) {
        const auto cpu = value.toObject();
        recorder_.transition("cpu:" + cpu.value("device_id").toString(), picked(cpu, {"device_id", "state", "enabled", "error"}),
                             "cpu_miner");
    }
    observeChain(network, live.value("network_issue").toString(), nowMs);
    observeGpus(sample.value("hardware").toObject(), nowMs);
    observeProgress(ticket, nowMs);

    // Proves that Horizon was alive while nothing changed.
    if (nowMs - heartbeat_ < heartbeatMs && nowMs >= heartbeat_) return;
    heartbeat_ = nowMs;
    auto beat = work;
    beat.insert("requested", requested_);
    if (rateOf(ticket) > 0) beat.insert("rate", rateOf(ticket));
    if (height_ >= 0) beat.insert("height", height_);
    QJsonArray load;
    for (const auto& value : sample.value("hardware").toObject().value("devices").toArray())
        load.append(value.toObject().value("utilization_percent"));
    beat.insert("gpu_percent", load);
    beat.insert("horizon_memory_mb", ownMemoryBytes() / 1048576);
    if (packets_) beat.insert("miner_silent_s", (nowMs - lastPacket_) / 1000);
    recorder_.record("heartbeat", beat);
}

void FlightObserver::observeChain(const QJsonObject& network, const QString& issue, qint64 nowMs)
{
    static const QRegularExpression height("\\s*CHAIN HEIGHT (\\d+)\\s*\\x{00B7}?");
    const auto text = network.value("status").toString();
    const auto found = height.match(text);
    const auto now = network.contains("height") ? network.value("height").toInteger(-1)
                     : found.hasMatch()         ? found.captured(1).toLongLong()
                                                : -1;
    auto state = text;
    state.remove(height);
    QJsonObject link{{"state", state.simplified()}};
    if (!issue.isEmpty()) link.insert("issue", issue);
    if (!state.isEmpty()) recorder_.transition("network", link);
    const auto core = picked(network, {"core_state", "peers", "synchronizing", "initial_block_download"});
    if (!core.isEmpty()) recorder_.transition("core", core);

    if (now >= 0 && now != height_) {
        QJsonObject detail{{"height", now}};
        if (height_ >= 0) detail.insert("after_s", (nowMs - heightSince_) / 1000);
        if (now < height_) detail.insert("went_back_from", height_);
        recorder_.record("chain_height", detail);
        height_ = now;
        heightSince_ = nowMs;
        chainStalled_ = false;
    } else if (height_ >= 0 && !chainStalled_ && nowMs - heightSince_ >= chainStallMs) {
        chainStalled_ = true;
        recorder_.record("chain_not_moving", {{"height", height_}, {"for_min", (nowMs - heightSince_) / minute}});
    }
}

void FlightObserver::observeGpus(const QJsonObject& hardware, qint64 nowMs)
{
    if (hardware.value("stale").toBool()) return;
    QJsonArray names;
    for (const auto& value : hardware.value("devices").toArray()) {
        const auto device = value.toObject();
        if (device.value("kind").toString("GPU") != "GPU") continue;
        const auto name = device.value("name").toString();
        names.append(name);
        const auto id = device.value("id").toString();
        if (device.value("throttle_authoritative").toBool()) {
            // A working card touches its power limit at every other reading: only heat and hardware are worth a line.
            // A hot card leaves its limit and comes back several times a minute: it is over once it stays away.
            const auto limit = device.value("throttle_class").toString();
            const bool free = limit == "NONE" || limit == "POWER/CURRENT";
            if (!free) limitedAt_[id] = nowMs;
            const auto limitedAt = limitedAt_.value(id);
            if (!free || !limitedAt || nowMs < limitedAt || nowMs - limitedAt >= limitOverMs)
                recorder_.transition("throttle:" + id, {{"device", name}, {"limit", free ? QStringLiteral("NONE") : limit}}, "gpu_limit");
        }
        if (!device.value("utilization_percent").isDouble()) continue;
        const auto load = device.value("utilization_percent").toDouble();
        auto& gpu = gpus_[id];
        if (!requested_) {
            gpu = {};
            continue;
        }
        // Short dips between two pieces of work are normal: only a lasting
        // change of state is worth an event.
        gpu.low = load < 5 ? gpu.low + 1 : 0;
        gpu.high = load >= 20 ? gpu.high + 1 : 0;
        const bool becameIdle = gpu.low >= 3 && !gpu.idle, becameBusy = gpu.high >= 2 && !gpu.busy;
        if (!becameIdle && !becameBusy) continue;
        QJsonObject event{{"device", name}, {"state", becameIdle ? "idle" : "busy"}, {"percent", load}, {"phase", phase_}};
        for (const auto* key : {"temperature_c", "power_watts"})
            if (device.value(key).isDouble()) event.insert(key, device.value(key));
        if (gpu.since) event.insert("previous_lasted_s", (nowMs - gpu.since) / 1000);
        gpu.idle = becameIdle;
        gpu.busy = becameBusy;
        gpu.since = nowMs;
        recorder_.record("gpu", event);
    }
    recorder_.transition("gpu_list", {{"devices", names}});
}

void FlightObserver::observeProgress(const QJsonObject& ticket, qint64 nowMs)
{
    if (phase_ != "Searching") {
        progress_.clear();
        progressStalled_ = false;
        return;
    }
    const auto position = ticket.value("ticket_number").toString() + ':' + ticket.value("positions").toString();
    if (position != progress_) {
        if (progressStalled_) recorder_.record("progress_resumed", {{"after_s", (nowMs - progressSince_) / 1000}});
        progress_ = position;
        progressSince_ = nowMs;
        progressStalled_ = false;
    } else if (!progressStalled_ && nowMs - progressSince_ >= progressStallMs) {
        progressStalled_ = true;
        recorder_.record("progress_stalled", picked(ticket, {"ticket_number", "work_role", "positions", "positions_total"}));
    }
    const auto rate = rateOf(ticket);
    if (rate <= 0 || nowMs - rateSince_ < minute) return;
    if (rate_ > 0 && rate > rate_ * 0.7 && rate < rate_ * 1.4) return;
    QJsonObject event{{"rate", rate}};
    if (rate_ > 0) event.insert("was", rate_);
    recorder_.record("rate", event);
    rate_ = rate;
    rateSince_ = nowMs;
}

void FlightObserver::miner(const QString& event, const QJsonObject& detail, qint64 nowMs)
{
    if (event != "packet") {
        auto value = detail;
        value.insert("event", event);
        recorder_.record("miner_process", value);
        return;
    }
    lastPacket_ = nowMs;
    ++packets_;
    if (detail.value("phase") == "computing") lastComputing_ = nowMs;
    auto said = picked(detail, {"phase", "work_role", "ticket_number", "message", "attempt", "http_status", "node"});
    said.insert("message", said.value("message").toString().left(256));
    recorder_.transition("miner_report", said);
}

void FlightObserver::nodes(const QJsonArray& results)
{
    qint64 lowest = -1, highest = -1;
    QHash<qint64, QString> heads;
    bool sameChain = true;
    for (const auto& value : results) {
        const auto node = value.toObject();
        auto state = picked(node, {"node", "host", "ok", "http_status", "error", "node_error", "ready", "work_issuer_ready",
                                   "identity_matches", "same_network"});
        const auto latency = node.value("latency_ms").toInteger(-1);
        if (latency >= 0) state.insert("speed", latency < 1000 ? "normal" : latency < 4000 ? "slow" : "very slow");
        recorder_.transition("node:" + node.value("host").toString() + node.value("node").toString(), state, "node");
        const auto height = node.value("height").toInteger(-1);
        if (height < 0) continue;
        lowest = lowest < 0 ? height : qMin(lowest, height);
        highest = qMax(highest, height);
        const auto head = node.value("head").toString();
        if (head.isEmpty() || node.value("same_network") == QJsonValue(false)) continue;
        sameChain &= heads.value(height, head) == head;
        heads.insert(height, head);
    }
    // One block apart is normal while a block travels.
    if (highest >= 0) recorder_.transition("nodes_agree", {{"same_height", highest - lowest <= 1}, {"same_chain", sameChain}});
}

void FlightObserver::minerFolder(const QJsonObject& listing)
{
    // Each failure overwrites the previous one in that folder: keep them all.
    auto failure = listing.value("last_failure").toObject();
    failure.remove("age_min");
    if (!failure.isEmpty()) recorder_.transition("miner_failure", failure);
    QJsonArray reports;
    for (const auto& value : listing.value("report_files").toArray()) {
        const auto row = value.toObject();
        reports.append(row.value("file").toString() + " of " + row.value("changed").toString());
    }
    recorder_.transition("miner_pending", {{"reports", reports}, {"audits_to_deliver", listing.value("audits_to_deliver")},
        {"waiting_files", QJsonArray::fromStringList(listing.value("waiting_files").toObject().keys())}});
}

QJsonObject FlightObserver::snapshot(qint64 nowMs) const
{
    QJsonObject result{{"observing_since", utcOrNull(firstSeen_)}, {"mining_requested", requested_},
                       {"last_computing", utcOrNull(lastComputing_)}, {"miner_packets", packets_},
                       {"last_miner_packet", utcOrNull(lastPacket_)}};
    if (requested_) result.insert("requested_since", utcOrNull(requestedSince_));
    if (height_ >= 0) {
        result.insert("chain_height", height_);
        result.insert("chain_height_since", utcOrNull(heightSince_));
    }
    for (const auto& gpu : gpus_)
        if (gpu.idle && gpu.since) result.insert("gpu_idle_s", (nowMs - gpu.since) / 1000);
    return result;
}

} // namespace pgn::diagnostics
