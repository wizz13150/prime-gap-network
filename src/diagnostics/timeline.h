#pragma once
// Diagnostic tab · the timeline (study of 9 Dec 2026, section 2.5, plan step 4). Each kind of event the flight
// recorder writes has a plain sentence, a group and a tone; an unknown kind is shown as it is, cleaned. Pure
// functions: the history is read off the interface thread by the caller.

#include "diagnostics/checks.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

namespace pgn::diagnostics {

enum class TimelineTone { Normal, Watch, Problem };

struct TimelineEntry {
    qint64 atMs = 0;
    CheckGroup group = CheckGroup::System;
    TimelineTone tone = TimelineTone::Normal;
    QString kind;
    QString sentence;  // "The chain went back from 18 432 to 18 430"
    QString detail;    // The recorded fields, cleaned, for the small print.
};

TimelineEntry timelineEntry(const QJsonObject& event);

// Signs of life and measurements: kept in the history file for a report, never a line of a list.
inline bool silentInHistory(const QString& kind) { return kind == "heartbeat" || kind == "interface_work"; }

// Newest first, without the silent ones; at most `limit` entries.
QList<TimelineEntry> timeline(const QJsonArray& history, int limit = 500);

// Three tracks over the last `spanMs` (Core, Mining, Nodes): for each of `slices` equal slices, the worst tone
// seen, or -1 when Horizon was not observing (no event at all in the slice, heartbeats included).
struct TimelineTracks {
    QList<int> core, mining, nodes;
};
TimelineTracks timelineTracks(const QJsonArray& history, qint64 nowMs, qint64 spanMs = 2 * 3600 * 1000, int slices = 48);

} // namespace pgn::diagnostics
