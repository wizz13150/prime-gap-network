#pragma once
// A card of another computer of the same person. The computer that owns the card says what its own screen shows; this one
// draws it with the same instruments, always with its age, and never shows an old value as a present one.
#include "ui/render/telemetry.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace pgn::ui {

struct RemoteCard {
    static constexpr qint64 FreshMs = 15000;
    QString computer, computerName;  // the certificate of the other computer, and its name
    FrontierResourceDevice device;
    FrontierTelemetrySnapshot lane;
    bool command{false};
    qint64 measuredAgeMs{0};         // when it was sent
    QElapsedTimer received;
    qint64 ageMs() const { return measuredAgeMs + (received.isValid() ? received.elapsed() : FreshMs); }
    bool fresh() const { return ageMs() <= FreshMs; }
    QString ageCaption() const
    {
        const auto seconds = (ageMs() + 999) / 1000;
        return seconds < 60 ? QString("%1 s ago").arg(seconds) : seconds < 3600 ? QString("%1 min ago").arg(seconds / 60)
            : seconds < 86400 ? QString("%1 h ago").arg(seconds / 3600) : QString("%1 d ago").arg(seconds / 86400);
    }
};

namespace remote_card {
struct LaneNumber { const char* name; std::optional<double> FrontierTelemetrySnapshot::* value; };
struct LaneText { const char* name; QString FrontierTelemetrySnapshot::* value; };
struct DeviceNumber { const char* name; std::optional<double> FrontierResourceDevice::* value; };
struct DeviceText { const char* name; QString FrontierResourceDevice::* value; };
inline constexpr LaneNumber LaneNumbers[] = {
    {"positions_s", &FrontierTelemetrySnapshot::e2ePositionsPerSecond}, {"window_positions_s", &FrontierTelemetrySnapshot::e2eWindowPositionsPerSecond},
    {"tests_s", &FrontierTelemetrySnapshot::powmPerSecond}, {"gaps_s", &FrontierTelemetrySnapshot::gapPairsTestedPerSecond}};
inline constexpr LaneText LaneTexts[] = {
    {"run", &FrontierTelemetrySnapshot::runId}, {"state", &FrontierTelemetrySnapshot::state}, {"start", &FrontierTelemetrySnapshot::domainStart},
    {"end", &FrontierTelemetrySnapshot::domainEnd}, {"done", &FrontierTelemetrySnapshot::rowsCompleted}, {"total", &FrontierTelemetrySnapshot::rowsTotal},
    {"gaps", &FrontierTelemetrySnapshot::cumulativeGapCandidates}};
inline constexpr DeviceNumber DeviceNumbers[] = {
    {"busy", &FrontierResourceDevice::utilizationPercent}, {"memory_busy", &FrontierResourceDevice::memoryUtilizationPercent},
    {"watts", &FrontierResourceDevice::powerWatts}, {"watts_limit", &FrontierResourceDevice::powerLimitWatts}, {"celsius", &FrontierResourceDevice::temperatureC},
    {"core_mhz", &FrontierResourceDevice::smClockMhz}, {"memory_mhz", &FrontierResourceDevice::memoryClockMhz}};
inline constexpr DeviceText DeviceTexts[] = {
    {"memory_used", &FrontierResourceDevice::memoryUsedBytes}, {"memory_total", &FrontierResourceDevice::memoryTotalBytes},
    {"limit", &FrontierResourceDevice::throttleClass}};
// What the instruments read beside the fields above. Nothing else of the other computer enters the state of a card.
inline constexpr const char* Counters[] = {"pgn_cumulative_tests", "pgn_source_time_ns", "pgn_clock_namespace", "pgn_cumulative_processed_gaps"};
inline constexpr const char* States[] = {"pgn_device_enabled", "pgn_device_draining", "pgn_process_running"};

inline QString digits(const QJsonValue& value)
{
    const auto text = value.toString();
    return text.size() <= 80 && std::all_of(text.cbegin(), text.cend(), [](QChar c) { return c >= '0' && c <= '9'; }) ? text : QString{};
}
inline QString word(const QJsonValue& value, qsizetype most)
{
    QString out;
    for (const auto letter : value.toString().left(most)) if (letter.isPrint()) out.append(letter);
    return out;
}
} // namespace remote_card

inline QJsonObject remoteCardView(const FrontierTelemetrySnapshot& lane, const FrontierResourceDevice& device)
{
    using namespace remote_card;
    QJsonObject out{{"stale", lane.stale}, {"sealed", lane.terminalSealed}};
    for (const auto& each : LaneNumbers) if (const auto& value = lane.*each.value) out.insert(each.name, *value);
    for (const auto& each : LaneTexts) if (!(lane.*each.value).isEmpty()) out.insert(each.name, lane.*each.value);
    for (const auto& each : DeviceNumbers) if (const auto& value = device.*each.value) out.insert(each.name, *value);
    for (const auto& each : DeviceTexts) if (!(device.*each.value).isEmpty()) out.insert(each.name, device.*each.value);
    out.insert("limit_known", device.throttleTelemetryAuthoritative);
    if (lane.numberBits) out.insert("bits", *lane.numberBits);
    for (const auto* name : Counters) if (const auto value = lane.raw.value(name).toVariant().toString(); !value.isEmpty()) out.insert(name, value);
    for (const auto* name : States) out.insert(name, lane.raw.value(name).toBool());
    if (lane.raw.value("pgn_work_role") == "audit") out.insert("audit", true);
    if (const auto minimum = lane.raw.value("pgn_native_min_gap").toVariant().toInt(); minimum > 0) out.insert("minimum_gap", minimum);
    return out;
}

inline RemoteCard readRemoteCard(const QString& id, const QString& name, const QJsonObject& view, qint64 sequence)
{
    using namespace remote_card;
    const auto number = [&](const char* key) -> std::optional<double> {
        const auto value = view.value(key);
        return value.isDouble() && std::isfinite(value.toDouble()) && value.toDouble() >= 0 ? std::optional(value.toDouble()) : std::nullopt;
    };
    RemoteCard out;
    out.received.start();
    auto& device = out.device;
    auto& lane = out.lane;
    device.deviceId = lane.gpuUuid = id;
    device.kind = "GPU";
    device.name = lane.gpuName = word(name, 64);
    for (const auto& each : LaneNumbers) lane.*each.value = number(each.name);
    for (const auto& each : DeviceNumbers) device.*each.value = number(each.name);
    for (const auto& each : DeviceTexts) device.*each.value = word(view.value(each.name), 32);
    for (const auto& each : LaneTexts) lane.*each.value = each.value == &FrontierTelemetrySnapshot::runId || each.value == &FrontierTelemetrySnapshot::state
        ? word(view.value(each.name), 80) : digits(view.value(each.name));
    device.throttleTelemetryAuthoritative = view.value("limit_known").toBool();
    if (const auto bits = number("bits"); bits && *bits < 100000) lane.numberBits = int(*bits);
    lane.gpuSmUtilPercent = device.utilizationPercent;
    lane.gpuMemoryUtilPercent = device.memoryUtilizationPercent;
    lane.gpuVramUsedBytes = device.memoryUsedBytes;
    lane.gpuVramTotalBytes = device.memoryTotalBytes;
    lane.gpuPowerWatts = device.powerWatts;
    lane.gpuPowerLimitWatts = device.powerLimitWatts;
    lane.gpuTemperatureC = device.temperatureC;
    lane.sourceMode = "live";
    lane.producerStatus = lane.state;
    lane.authoritative = true;
    lane.stale = view.value("stale").toBool();
    lane.terminalSealed = view.value("sealed").toBool();
    lane.sequence = sequence;
    lane.observedUtc = QDateTime::currentDateTimeUtc();
    for (const auto* name : Counters) lane.raw.insert(name, QLatin1String(name) == QLatin1String("pgn_clock_namespace") ? word(view.value(name), 80) : digits(view.value(name)));
    for (const auto* name : States) lane.raw.insert(name, view.value(name).toBool());
    lane.raw.insert("legacy_miner_bound", view.value("pgn_process_running").toBool());
    lane.raw.insert("pgn_work_role", view.value("audit").toBool() ? "audit" : "search");
    if (const auto rate = lane.gapPairsTestedPerSecond) lane.raw.insert("pgn_processed_gaps_per_second", *rate);
    if (const auto minimum = number("minimum_gap"); minimum && *minimum < 1e6) lane.raw.insert("pgn_native_min_gap", int(*minimum));
    lane.raw.insert("pgn_remote_card", true);
    return out;
}

} // namespace pgn::ui
