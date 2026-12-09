#pragma once
// Diagnostic tab · the timeline page (study of 9 Dec 2026, section 2.5, plan step 4): three tracks over two hours
// (Core, Mining, Nodes; empty where Horizon was not observing), then the events, newest first, with a filter.

#include "diagnostics/timeline.h"

#include <QWidget>

#include <functional>

namespace pgn::ui {

QWidget* createDiagnosticTimelineView(QWidget* parent = nullptr);
void presentDiagnosticTimeline(QWidget* view, const QList<pgn::diagnostics::TimelineEntry>& entries,
                               const pgn::diagnostics::TimelineTracks& tracks, qint64 nowMs);
// Called when the page wants fresh events (shown, or "Refresh").
void setDiagnosticTimelineRefresh(QWidget* view, std::function<void()> refresh);

} // namespace pgn::ui
