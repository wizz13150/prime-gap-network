#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

namespace pgn::diagnostics {

struct Findings {
    QStringList problems;  // Most likely cause first.
    QStringList notes;     // Worth knowing, probably not the cause.
};

// Recognises known situations. "report" is the document of status.json; parts
// that could not be collected are simply absent from it.
Findings findings(const QJsonObject& report, const QJsonArray& history);

// SUMMARY.txt: the findings, the current state and the last events.
QString summaryText(const QJsonObject& report, const QJsonArray& history);

} // namespace pgn::diagnostics
