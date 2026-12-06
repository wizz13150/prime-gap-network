#pragma once

#include "diagnostics/node_probe.h"

namespace pgn::diagnostics {

// What the mining program keeps in its own folder, read field by field: never
// a key, a signature, an audit answer or a gap table.
struct MinerInventory {
    QJsonObject description;
    MinerIdentity identity;
};

MinerInventory minerInventory(const QString& stateDirectory, qint64 nowMs);

// The end of a log file, redacted, starting on a whole line.
QByteArray logTail(const QString& path, qint64 maximumBytes, bool withoutWalletLines = false);

} // namespace pgn::diagnostics
