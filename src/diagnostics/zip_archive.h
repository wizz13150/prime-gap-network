#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <memory>

class QIODevice;

namespace pgn::diagnostics {

struct ZipEntry {
    QString name;
    QByteArray data;
};

// Small archives of text, built in memory.
QByteArray zipArchive(const QList<ZipEntry>& entries);
// Entries of an archive made by a bundled program; empty when it is not one.
QList<ZipEntry> readZipArchive(const QByteArray& archive, qint64 maximumBytes = 16 * 1024 * 1024);

// An archive of any size, written as it comes: one entry after the other, none kept in memory.
class ZipStream {
public:
    explicit ZipStream(QIODevice& out);
    ~ZipStream();
    void begin(const QString& name);
    void write(const QByteArray& data);
    void end();
    void finish();

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace pgn::diagnostics
