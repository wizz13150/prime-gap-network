#pragma once
#include <QSaveFile>
#include <QString>

// A table any spreadsheet opens: UTF-8 with its mark, commas, every text between quotes (RFC 4180).
namespace pgn::wallet {
inline const QByteArray CsvMark("\xef\xbb\xbf"); // makes Excel read the accents
inline QString csvQuoted(QString cell)
{
    // A spreadsheet runs a cell that starts with one of these signs: the apostrophe keeps it a text.
    if (!cell.isEmpty() && QStringLiteral("=+-@").contains(cell.front())) cell.prepend('\'');
    return '"' + cell.replace('"', "\"\"") + '"';
}
// Writes the whole file or leaves the former one. Answers with the reason of a failure, or an empty text.
inline QString saveWhole(const QString& path, const QByteArray& bytes)
{
    QSaveFile file(path);
    // flush() first: QSaveFile::commit() alone calls a full disk a success and puts an empty file in place (seen 23 Dec 2026).
    const bool good = file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush() && file.commit();
    return good ? QString{} : file.errorString().isEmpty() ? QStringLiteral("The file could not be written.") : file.errorString();
}
}
