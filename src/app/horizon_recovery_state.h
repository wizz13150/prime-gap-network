#pragma once

#include "ui/recovery_state.h"

#include <QDate>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

namespace pgn::app {

using RecoveryReservations = std::map<ui::RecoveryReportKey, ui::RecoveryHundredths>;

inline std::optional<std::uint64_t> recoveryUnsigned(const QJsonValue& value)
{
    if (value.isString()) {
        bool ok = false;
        const auto result = value.toString().toULongLong(&ok);
        if (ok) return result;
    }
    const auto number = value.toInteger(-1);
    if (number >= 0) return std::uint64_t(number);
    return {};
}

inline std::optional<ui::RecoveryReportKey> recoveryReport(const QJsonObject& object, const char* numberKey)
{
    auto number = recoveryUnsigned(object.value("number"));
    if (!number) number = recoveryUnsigned(object.value(numberKey));
    if (!number) return {};
    const auto report = object.value("report");
    const auto identity = report.isArray()
        ? QString::fromUtf8(QJsonDocument(report.toArray()).toJson(QJsonDocument::Compact))
        : report.toString();
    return ui::RecoveryReportKey{*number, identity.toStdString()};
}

inline std::optional<ui::RecoveryHundredths> recoveryHundredths(const QJsonValue& value)
{
    if (!value.isArray()) return {};
    ui::RecoveryHundredths cells;
    for (const auto& cell : value.toArray()) {
        const auto index = cell.toInt();
        if (index >= 1 && index <= 100) cells.set(std::size_t(index - 1));
    }
    return cells;
}

inline std::optional<std::chrono::sys_days> recoveryDate(const QJsonValue& value)
{
    using namespace std::chrono;
    const auto date = QDate::fromString(value.toString(), Qt::ISODate);
    if (!date.isValid() || date.year() < 1 || date.year() > 9999) return {};
    return sys_days{year{date.year()} / unsigned(date.month()) / unsigned(date.day())};
}

inline QString recoveryDateText(std::chrono::sys_days date)
{
    const std::chrono::year_month_day parts{date};
    return QDate(int(parts.year()), int(unsigned(parts.month())), int(unsigned(parts.day()))).toString(Qt::ISODate);
}

inline std::optional<ui::RecoverySource> recoverySource(const QJsonValue& value)
{
    using enum ui::RecoverySource;
    const auto source = value.toString().toLower();
    if (source == "available") return Available;
    if (source == "requested") return Requested;
    if (source == "receiving") return Receiving;
    if (source == "noknownsource" || source == "no_known_source") return NoKnownSource;
    return {};
}

inline ui::RecoveryState readRecoveryState(const QJsonObject& snapshot, RecoveryReservations* reservations = nullptr)
{
    using namespace ui;
    if (reservations) reservations->clear();
    RecoveryState state;
    state.status = snapshot.value("status").toString().toStdString();
    state.workStatus = snapshot.value("workStatus").toString().toStdString();
    state.activeDevice = snapshot.value("device").toString().toStdString();
    if (const auto last = snapshot.value("lastCommand").toObject(); last.value("accepted").isBool() && !last.value("accepted").toBool())
        state.refusedCommand = last.value("id").toString().toStdString();
    state.startedCommand = snapshot.value("startedCommand").toString().toStdString();
    const auto devices = snapshot.value("devices");
    const auto rates = snapshot.value("measuredHundredthTimeByDevice").toObject();
    state.deviceAdmissionKnown = devices.isArray();
    for (const auto& value : devices.toArray()) {
        const auto device = value.toObject();
        const auto id = device.value("id").toString();
        if (id.isEmpty()) continue;
        RecoveryDevice candidate{id.toStdString(), device.value("name").toString().toStdString(),
                                 device.value("idle").toBool(), {}};
        const auto millis = rates.value(id.toLower()).toInteger();
        if (millis > 0) candidate.hundredthTime = std::chrono::milliseconds(millis);
        state.devices.push_back(std::move(candidate));
    }
    state.refreshStep = snapshot.value("refreshStep").toString().toStdString();
    state.ownLists = recoveryUnsigned(snapshot.value("ownLists")).value_or(0);
    state.freeBytes = recoveryUnsigned(snapshot.value("freeBytes"));
    auto millis = snapshot.value("measuredHundredthTime").toDouble();
    const auto rate = snapshot.value("rateCentilesPerSecond").toDouble();
    if (rate > 0) millis = 1000 / rate;
    if (millis > 0 && millis < static_cast<double>(std::numeric_limits<qint64>::max()))
        state.measuredHundredthTime = std::chrono::milliseconds(std::max<qint64>(1, std::llround(millis)));
    if (const auto source = snapshot.value("tickets"); source.isArray()) {
        const auto tickets = source.toArray();
        state.tickets.emplace().reserve(std::size_t(tickets.size()));
        for (const auto& value : tickets) {
            const auto row = value.toObject();
            const auto key = recoveryReport(row, "id");
            if (!key) continue;
            RecoveryTicket ticket;
            ticket.id = *key;
            if (const auto local = row.value("local"); local.isBool()) ticket.local = local.toBool();
            ticket.source = recoverySource(row.value("source"));
            if (reservations) {
                if (const auto centiles = recoveryHundredths(row.value("peerCentiles"))) {
                    reservations->emplace(*key, *centiles);
                }
            }
            ticket.sourceName = row.value("sourceName").toString().toStdString();
            ticket.verified = recoveryHundredths(row.value("verified"));
            ticket.conflicts = recoveryHundredths(row.value("conflicts")).value_or(RecoveryHundredths{});
            ticket.unavailable = recoveryHundredths(row.value("unavailable")).value_or(RecoveryHundredths{});
            ticket.auditDate = recoveryDate(row.value("auditDate"));
            state.tickets->push_back(std::move(ticket));
        }
    }
    if (const auto nodes = snapshot.value("peers"); nodes.isArray()) {
        state.peers.emplace();
        for (const auto& value : nodes.toArray()) {
            const auto row = value.toObject();
            RecoveryPeer peer{row.value("id").toString().toStdString(), row.value("name").toString().toStdString(),
                              recoveryUnsigned(row.value("lists")), {}};
            if (const auto incoming = row.value("incoming").toObject(); !incoming.isEmpty())
                peer.incoming = RecoveryIncoming{recoveryUnsigned(incoming.value("lists")), recoveryUnsigned(incoming.value("bytes"))};
            state.peers->push_back(std::move(peer));
        }
    }
    for (const auto& value : snapshot.value("transfers").toArray()) {
        const auto row = value.toObject();
        const auto serial = recoveryUnsigned(row.value("serial"));
        if (const auto key = recoveryReport(row, "ticket"); key && serial)
            state.transfers.push_back({*serial, row.value("peer").toString().toStdString(), *key, row.value("outgoing").toBool()});
    }
    const auto work = snapshot.value("work").toObject();
    const auto phase = snapshot.value("phase").toString(work.value("phase").toString()).toLower();
    if (phase == "running") state.phase = RecoveryPhase::Running;
    else if (phase == "resumed") state.phase = RecoveryPhase::Resumed;
    else if (phase == "stopped" || phase == "paused") state.phase = RecoveryPhase::Stopped;
    else if (phase == "complete") state.phase = RecoveryPhase::Complete;
    else if (phase == "idle") state.phase = RecoveryPhase::Idle;
    if (const auto key = recoveryReport(work, "ticket")) {
        auto& current = state.work.emplace();
        current.ticket = *key;
        current.verified = recoveryHundredths(work.value("verified"));
        if (state.tickets && !current.verified) {
            const auto row = std::ranges::find(*state.tickets, *key, &RecoveryTicket::id);
            if (row != state.tickets->end()) current.verified = row->verified;
        }
        if (current.verified) current.saved = unsigned(current.verified->count());
        else if (const auto saved = recoveryUnsigned(work.value("saved")); saved && *saved <= 100)
            current.saved = unsigned(*saved);
        if (const auto index = recoveryUnsigned(work.value("current")); index && *index >= 1 && *index <= 100)
            current.current = unsigned(*index);
        const auto step = work.value("step").toString().toLower();
        if (step == "compute") current.step = RecoveryStep::Compute;
        else if (step == "check") current.step = RecoveryStep::Check;
        else if (step == "saveandshare" || step == "save" || step == "save_and_share") current.step = RecoveryStep::SaveAndShare;
        if (const auto expected = work.value("expected"); expected.isString()) current.expected = expected.toString().toStdString();
        if (const auto calculated = work.value("calculated"); calculated.isString()) current.calculated = calculated.toString().toStdString();
        current.status = work.value("status").toString().toStdString();
    }
    state.canStart = state.tickets.has_value() && state.status.empty() && snapshot.value("canStart").toBool(true);
    return state;
}

inline ui::RecoveryPlan previewRecovery(const ui::RecoveryState& state, const ui::RecoverySelection& selection,
                                       const RecoveryReservations& reservations = {})
{
    using namespace ui;
    if (!state.tickets) return {};
    auto budget = std::numeric_limits<std::uint64_t>::max();
    bool withoutEstimate = false;
    if (selection.scope == RecoveryScope::Duration) {
        const auto time = recoveryHundredthTime(state, selection);
        if (!selection.duration) return {};
        withoutEstimate = !time;
        if (time) {
            const auto seconds = static_cast<long double>(selection.duration->count());
            const auto units = seconds * 1000 / time->count();
            if (units < static_cast<long double>(budget)) budget = static_cast<std::uint64_t>(units);
        }
    }
    RecoveryPlan plan;
    auto& reports = plan.tickets.emplace();
    std::uint64_t remaining = 0;
    for (const auto& row : *state.tickets) {
        if (row.local != false || !row.verified) continue;
        const auto peer = reservations.find(row.id);
        if (peer == reservations.end() && (row.source == RecoverySource::Receiving
            || row.source == RecoverySource::Requested || row.source == RecoverySource::Available)) continue;
        if (selection.scope == RecoveryScope::Zone
            && (row.id.number < selection.firstTicket || row.id.number > selection.lastTicket)) continue;
        if (selection.scope == RecoveryScope::Dates
            && (!row.auditDate || row.auditDate < selection.firstDate || row.auditDate > selection.lastDate)) continue;
        if (selection.scope == RecoveryScope::Count && reports.size() >= selection.count.value_or(0)) break;
        if (remaining == budget) break;
        auto missing = ~(*row.verified | row.unavailable | row.conflicts);
        if (missing.none()) continue;
        if (peer != reservations.end()) missing &= ~peer->second;
        if (withoutEstimate && missing.any()) return RecoveryPlan{{}, {}, {}, true};
        reports.push_back(row.id);
        remaining += std::min<std::uint64_t>(missing.count(), budget - remaining);
    }
    plan.hundredths = remaining;
    return plan;
}

inline QJsonObject recoveryScope(const ui::RecoverySelection& selection)
{
    using enum ui::RecoveryScope;
    switch (selection.scope) {
    case All: return {{"kind", "all"}};
    case Zone: return {{"kind", "zone"}, {"start", QString::number(*selection.firstTicket)},
                       {"end", QString::number(*selection.lastTicket)}};
    case Dates: return {{"kind", "dates"}, {"start", recoveryDateText(*selection.firstDate)},
                        {"end", recoveryDateText(*selection.lastDate)}};
    case Count: return {{"kind", "count"}, {"count", static_cast<qint64>(*selection.count)}};
    case Duration: return {{"kind", "duration"}, {"seconds", qint64(selection.duration->count())}};
    }
    return {};
}

}
