#pragma once
// The checks of the Diagnostic tab (study of 9 Dec 2026, section 2.4, plan step 1), without any interface.
// Five rules: never green without a measurement; one piece of evidence per line (the measured value, its
// threshold); one red line per cause (what depends on a failed check waits for it, in the order System,
// Network, Chain, Wallet, Engine, Tickets); nothing read beyond the report (no file of the engine, no new
// network call); an action only on a measured cause.
// The checks read the report through the same Reader as SUMMARY.txt (summary_reader.h): one reading, two
// presentations.

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

namespace pgn::diagnostics {

enum class CheckState { Ok, Watch, Problem, NotMeasured, Waiting, NotApplicable };
enum class CheckGroup { System, Network, Chain, Wallet, Engine, Tickets, Gpu, Updater };

struct Check {
    QString id;                // "CHN-01"
    CheckGroup group = CheckGroup::System;
    CheckState state = CheckState::NotMeasured;
    QString title;             // what is checked
    QString evidence;          // what was measured, and against which threshold
    QString cause;             // who can act: "this computer", "the network", "the version"; empty when unknown
    QString action;            // a safe action's id, only on a measured cause; empty when none
    QString dependsOn;         // for Waiting: the check this one waits for
    qint64 measuredAt = 0;     // ms since epoch; 0 when not measured
};

QList<Check> runChecks(const QJsonObject& report, const QJsonArray& history);

const char* checkStateName(CheckState state);
const char* checkGroupName(CheckGroup group);

struct CheckCounts {
    int ok = 0, watch = 0, problem = 0, notMeasured = 0, waiting = 0, notApplicable = 0;
};
CheckCounts countChecks(const QList<Check>& checks);

} // namespace pgn::diagnostics
