#pragma once
// Diagnostic tab · the "doctor" view (study of 9 Dec 2026, plan step 3): a headline card with a ring of counts,
// a strip of the eight groups, then every check by group, with its evidence, what it waits for, and an action
// button only when the action is registered and the cause is measured.

#include "diagnostics/checks.h"

#include <QMap>
#include <QString>
#include <QWidget>

#include <functional>

namespace pgn::ui {

QWidget* createDiagnosticDoctorView(QWidget* parent = nullptr);
// Shows a new run of the checks. checkedAtMs: when the report was taken.
void presentDiagnosticChecks(QWidget* view, const QList<pgn::diagnostics::Check>& checks, const QString& role, qint64 checkedAtMs);
// Safe actions by id (see doctorActionLabel); a button appears only for a registered id.
void setDiagnosticDoctorActions(QWidget* view, const QMap<QString, std::function<void()>>& actions);
// "Run all checks again" and "Copy report for Discord"; a button without a callback stays hidden.
void setDiagnosticDoctorCallbacks(QWidget* view, std::function<void()> runAgain, std::function<void()> copyReport);
// A short line under the buttons ("Copied: 1 412 characters"); empty hides it.
void setDiagnosticDoctorNotice(QWidget* view, const QString& text);

} // namespace pgn::ui
