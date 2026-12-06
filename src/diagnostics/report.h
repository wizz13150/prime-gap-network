#pragma once

#include "diagnostics/flight_recorder.h"
#include "diagnostics/zip_archive.h"

#include <QMap>

namespace pgn::diagnostics {

// Everything the export needs, gathered before leaving the interface thread.
struct ReportInput {
    QJsonObject capture;         // Samples and context of the capture view.
    QByteArray engineArchive;    // What the bundled exporter produced, if it did.
    QString engineError;
    QJsonObject observer;        // FlightObserver::snapshot().
    QJsonArray nodes;
    QJsonObject miner;
    QString role;
    QString minerAddress;
    QMap<QString, QString> disks;     // Label to folder.
    QMap<QString, QString> programs;  // Label to file.
    QMap<QString, QString> logs;      // Name in the archive to file.
    QJsonObject parts;                // Other sections of status.json, such as a fresh "sample".
};

// Reads files and compresses: never call it from the interface thread.
QByteArray buildReport(const ReportInput& input, FlightRecorder& recorder);

// The exact list of what the archive holds and leaves out.
QString reportReadme();

} // namespace pgn::diagnostics
