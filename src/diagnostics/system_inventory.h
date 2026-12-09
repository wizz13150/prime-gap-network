#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QString>

namespace pgn::diagnostics {

// Exactly the name of a program that PGN installs, with or without ".exe".
bool pgnProgram(const QString& fileName);

// Memory currently used by this process, zero when unknown.
qint64 ownMemoryBytes();

// Operating system, processor, display drivers, memory, uptime and power.
QJsonObject systemInventory();
// Free space of the disks behind these folders, by label.
QJsonArray diskInventory(const QMap<QString, QString>& folders);
// Running PGN programs: name, identifier and memory only.
QJsonArray processInventory();
// Size, date and SHA-256 of installed programs, by label.
QJsonArray fileInventory(const QMap<QString, QString>& files);
// Recent Windows reports of driver resets, power losses and PGN crashes.
QJsonArray systemIncidents(int hours);

// Diagnostic study of 9 Dec 2026, step 7d. One Windows Defender event (1116 detected, 1117 acted) as XML: the PGN
// program it names ({utc, id, program, threat}), or empty when it names none. Never the path: only the program's
// own file name, which PGN chose. Pure, so it is tested on any system.
QJsonObject defenderDetection(const QString& eventXml);
// The Defender detections of PGN programs in the last hours: {"read": true, "detections": [...]}. "read" is false
// when the log could not be opened (another antivirus, a policy); empty outside Windows.
QJsonObject antivirusDetections(int hours);

} // namespace pgn::diagnostics
