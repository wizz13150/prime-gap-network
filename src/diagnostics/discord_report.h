#pragma once
// Diagnostic tab · the text to paste on Discord (study of 9 Dec 2026, section 2.6, plan step 5). Public text, so
// stricter than the ZIP: under 2,000 characters (one Discord message), no local path even without an account
// name (the folder's role instead), no GPU hardware id, no IP address, no wallet name, no amount. It starts
// with a short reference that the ZIP can carry too, to match the two.

#include "diagnostics/checks.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

namespace pgn::diagnostics {

inline constexpr int DiscordLimit = 2000;

// "7F3A-21C0": from the report's time and the recorder's session.
QString reportReference(const QJsonObject& report);

// The public form of any text: the Redactor, then local folders, GPU ids and remote host names.
QString publicText(QString text);

QString discordReport(const QList<Check>& checks, const QJsonObject& report, const QJsonArray& history);

} // namespace pgn::diagnostics
