#pragma once

#include "diagnostics/node_probe.h"

namespace pgn::diagnostics {

// What the mining program keeps in its own folder, read field by field: never
// a key, a signature, an audit answer or a gap table.
struct MinerInventory {
    QJsonObject description;
    MinerIdentity identity;
};

// Opens the miner's files: only when the user saves a report. On Windows a file
// that is open cannot be replaced, and the mining program stops on that error.
MinerInventory minerInventory(const QString& stateDirectory, qint64 nowMs);

// For regular polling: names and dates of those files, which stay closed. Only
// the record of the last failure is read; the mining program tolerates that.
QJsonObject minerListing(const QString& stateDirectory, qint64 nowMs);

// The end of a log file, redacted, starting on a whole line.
QByteArray logTail(const QString& path, qint64 maximumBytes, bool withoutWalletLines = false);

} // namespace pgn::diagnostics
