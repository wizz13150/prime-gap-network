#pragma once
// The ticket a card works on, as its own computer shows it in tab 01. It goes to the linked computers that may see this
// card, which draw it in the same rail and the same tables: only what they draw leaves, and only plain values enter.
// Session and history are those of the computer that has the card.
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace pgn::ui {

namespace remote_work {
inline constexpr const char* Fields[] = {"phase", "message", "title", "ticket_id", "ticket_number", "work_role", "request_id", "stream_id",
    "local_sequence", "compute_epoch", "start", "end", "positions", "positions_total", "positions_label", "bits", "minimum_gap",
    "target_merit", "eta_rate", "speed_rate", "tests", "compute_time_ns", "ticket_search_elapsed_ns", "completed_search_timing",
    "audit_service", "audit_active_range", "progress_scope", "source_age_ns", "source_stale", "sample_stale", "validation_state"};
inline constexpr int Rows = 15, Depth = 6, Items = 512, Letters = 400;
inline constexpr const char* Totals[] = {"statistics", "completed_tickets", "ticket_count", "positions", "tests", "active_time_ns",
    "completed_timed_tickets", "completed_compute_time_ns", "distinct_gold_discoveries", "since_utc"};

inline QJsonValue plain(const QJsonValue& value, int depth = Depth)
{
    if (value.isString()) {
        QString out;
        for (const auto letter : value.toString().left(Letters)) if (letter.isPrint() && letter != '<' && letter != '>') out.append(letter);
        return out;
    }
    if (depth == 0 && (value.isObject() || value.isArray())) return {};
    int left = Items;
    if (value.isObject()) {
        QJsonObject out;
        const auto object = value.toObject();
        for (auto each = object.begin(); each != object.end() && left > 0; ++each, --left) out.insert(each.key().left(64), plain(each.value(), depth - 1));
        return out;
    }
    if (value.isArray()) {
        QJsonArray out;
        for (const auto& each : value.toArray()) if (left-- > 0) out.append(plain(each, depth - 1));
        return out;
    }
    return value;
}

inline QJsonArray rows(const QJsonArray& found, int most)
{
    QJsonArray out;
    for (const auto& each : found) {
        if (out.size() == most) break;
        const auto row = each.toObject();
        out.append(QJsonObject{{"lower_prime", plain(row.value("lower_prime"))}, {"upper_prime", plain(row.value("upper_prime"))},
                               {"gap", row.value("gap").toInt()}, {"merit", plain(row.value("merit"))}});
    }
    return out;
}

inline QJsonObject taken(const QJsonObject& frame)
{
    QJsonObject out;
    for (const auto* name : Fields) if (const auto value = frame.value(name); !value.isUndefined()) out.insert(name, plain(value));
    const auto scopes = frame.value("scopes").toObject();
    QJsonObject sent;
    for (const auto* name : {"ticket", "session", "history"}) {
        const auto found = scopes.value(name).toObject();
        if (found.isEmpty()) continue;
        const bool ticket = QLatin1String(name) == QLatin1String("ticket");
        QJsonObject scope;
        for (const auto* total : Totals) if (const auto value = found.value(total); !value.isUndefined()) scope.insert(total, plain(value));
        scope.insert("best", rows(found.value("best").toArray(), ticket ? Rows : 1));  // the others only say their largest gap
        if (ticket) scope.insert("recent", rows(found.value("recent").toArray(), Rows));
        sent.insert(name, scope);
    }
    if (!sent.isEmpty()) out.insert("scopes", sent);
    return out;
}
} // namespace remote_work

// scopes: the session and the history of this computer, which its results view keeps.
inline QJsonObject remoteWork(QJsonObject frame, const QJsonObject& scopes = {})
{
    if (frame.isEmpty()) return {};
    auto all = frame.value("scopes").toObject();
    for (const auto* name : {"session", "history"}) all.insert(name, scopes.value(name));
    frame.insert("scopes", all);
    return remote_work::taken(frame);
}

// Back in the shape the rail and the tables read. A card that has not answered for a while keeps its last ticket, said as such.
inline QJsonObject readRemoteWork(const QString& card, const QString& name, const QJsonObject& work, bool fresh)
{
    auto out = remote_work::taken(work);
    if (out.value("ticket_id").toString().isEmpty() && out.value("phase").toString().isEmpty()) return {};
    out.insert("schema", "PGN_HORIZON_MINING_VIEW_V1");
    out.insert("source_device", card);
    out.insert("pgn_card_worker", true);
    out.insert("pgn_card_name", name);
    out.insert("pgn_remote_card", true);
    if (!fresh) {
        out.insert("source_stale", true);
        out.insert("phase", "Last reported");
    }
    if (out.value("work_role") != "audit") out.insert("record_pairs", out.value("scopes").toObject().value("ticket").toObject().value("best"));
    return out;
}

} // namespace pgn::ui
