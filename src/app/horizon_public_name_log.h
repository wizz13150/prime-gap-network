#pragma once

#include "diagnostics/flight_recorder.h"

namespace pgn::app {

// The public name and the profile binding retry quietly every minute. Their
// outcomes reach the flight log once each: a transition is written only when it
// differs from the last one, and "checking" merely precedes the next outcome.
inline bool publicNameOutcome(const QString& state) { return !state.isEmpty() && state != QStringLiteral("checking"); }

inline void recordPublicNameStatus(const QString& channel, const QString& state, const QString& detail)
{
    if (!publicNameOutcome(state)) return;
    diagnostics::recordTransition(channel, {{"state", state}, {"detail", detail.left(300)}});
}

} // namespace pgn::app
