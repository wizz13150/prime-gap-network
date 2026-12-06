#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

namespace pgn::diagnostics {

struct ZipEntry {
    QString name;
    QByteArray data;
};

// Small archives of text, built in memory.
QByteArray zipArchive(const QList<ZipEntry>& entries);
// Entries of an archive made by a bundled program; empty when it is not one.
QList<ZipEntry> readZipArchive(const QByteArray& archive, qint64 maximumBytes = 16 * 1024 * 1024);

} // namespace pgn::diagnostics
