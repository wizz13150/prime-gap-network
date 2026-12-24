#include "diagnostics/zip_archive.h"

#include <QDateTime>
#include <QIODevice>
#include <QtEndian>

#include <zlib.h>

#include <stdexcept>

namespace pgn::diagnostics {
namespace {

constexpr quint32 localMark = 0x04034b50, centralMark = 0x02014b50, endMark = 0x06054b50;
constexpr quint16 utf8Names = 0x0800, deflated = 8;

void put16(QByteArray& out, quint16 value)
{
    const auto little = qToLittleEndian(value);
    out.append(reinterpret_cast<const char*>(&little), 2);
}

void put32(QByteArray& out, quint32 value)
{
    const auto little = qToLittleEndian(value);
    out.append(reinterpret_cast<const char*>(&little), 4);
}

quint16 get16(const QByteArray& data, qsizetype at) { return qFromLittleEndian<quint16>(data.constData() + at); }
quint32 get32(const QByteArray& data, qsizetype at) { return qFromLittleEndian<quint32>(data.constData() + at); }

// ZIP holds raw streams: no zlib header, unlike qCompress.
QByteArray deflateRaw(const QByteArray& data)
{
    z_stream stream{};
    if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) return {};
    QByteArray out(qsizetype(deflateBound(&stream, uLong(data.size()))), Qt::Uninitialized);
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.constData()));
    stream.avail_in = uInt(data.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = uInt(out.size());
    const auto status = deflate(&stream, Z_FINISH);
    out.resize(qsizetype(stream.total_out));
    deflateEnd(&stream);
    return status == Z_STREAM_END ? out : QByteArray{};
}

QByteArray inflateRaw(const QByteArray& data, qsizetype size)
{
    z_stream stream{};
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return {};
    QByteArray out(size, Qt::Uninitialized);
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.constData()));
    stream.avail_in = uInt(data.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = uInt(out.size());
    const auto status = inflate(&stream, Z_FINISH);
    const bool complete = status == Z_STREAM_END && qsizetype(stream.total_out) == size;
    inflateEnd(&stream);
    return complete ? out : QByteArray{};
}

quint32 checksum(const QByteArray& data)
{
    return quint32(crc32(0, reinterpret_cast<const Bytef*>(data.constData()), uInt(data.size())));
}

} // namespace

QByteArray zipArchive(const QList<ZipEntry>& entries)
{
    const auto now = QDateTime::currentDateTime();
    const auto time = quint16(now.time().hour() << 11 | now.time().minute() << 5 | now.time().second() / 2);
    const auto date = quint16((now.date().year() - 1980) << 9 | now.date().month() << 5 | now.date().day());
    QByteArray out, directory;
    for (const auto& entry : entries) {
        const auto name = entry.name.toUtf8();
        const auto packed = deflateRaw(entry.data);
        QByteArray common;
        put16(common, 20);
        put16(common, utf8Names);
        put16(common, deflated);
        put16(common, time);
        put16(common, date);
        put32(common, checksum(entry.data));
        put32(common, quint32(packed.size()));
        put32(common, quint32(entry.data.size()));
        put16(common, quint16(name.size()));
        put16(common, 0);
        const auto offset = quint32(out.size());
        put32(out, localMark);
        out += common + name + packed;
        put32(directory, centralMark);
        put16(directory, 20);
        directory += common;
        put16(directory, 0);
        put16(directory, 0);
        put16(directory, 0);
        put32(directory, 0);
        put32(directory, offset);
        directory += name;
    }
    const auto start = quint32(out.size());
    out += directory;
    put32(out, endMark);
    put32(out, 0);
    put16(out, quint16(entries.size()));
    put16(out, quint16(entries.size()));
    put32(out, quint32(directory.size()));
    put32(out, start);
    put16(out, 0);
    return out;
}

struct ZipStream::State {
    QIODevice& out;
    z_stream stream{};
    bool open = false;
    QByteArray name, common, directory;
    quint32 crc = 0;
    qint64 at = 0, offset = 0, size = 0, packed = 0;
    int entries = 0;

    void put(const QByteArray& bytes)
    {
        out.write(bytes);
        at += bytes.size();
        if (at > 0xffffffffLL) throw std::runtime_error("the file would be over 4 GB");
    }
    void pack(const QByteArray& data, int flush)
    {
        stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.constData()));
        stream.avail_in = uInt(data.size());
        do {
            QByteArray some(1 << 16, Qt::Uninitialized);
            stream.next_out = reinterpret_cast<Bytef*>(some.data());
            stream.avail_out = uInt(some.size());
            deflate(&stream, flush);
            some.truncate(some.size() - qsizetype(stream.avail_out));
            packed += some.size();
            put(some);
        } while (!stream.avail_out);
    }
};

ZipStream::ZipStream(QIODevice& out) : state_(new State{out}) {}
ZipStream::~ZipStream() { if (state_->open) deflateEnd(&state_->stream); }

void ZipStream::begin(const QString& name)
{
    auto& s = *state_;
    s.stream = {};
    if (deflateInit2(&s.stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) throw std::bad_alloc();
    s.open = true;
    s.name = name.toUtf8();
    s.offset = s.at;
    s.crc = 0;
    s.size = s.packed = 0;
    const auto now = QDateTime::currentDateTime();
    s.common.clear();
    put16(s.common, 20);
    put16(s.common, utf8Names | 0x0008);  // the sizes follow the data
    put16(s.common, deflated);
    put16(s.common, quint16(now.time().hour() << 11 | now.time().minute() << 5 | now.time().second() / 2));
    put16(s.common, quint16((now.date().year() - 1980) << 9 | now.date().month() << 5 | now.date().day()));
    QByteArray head;
    put32(head, localMark);
    head += s.common;
    for (int i = 0; i < 3; ++i) put32(head, 0);
    put16(head, quint16(s.name.size()));
    put16(head, 0);
    s.put(head + s.name);
}

void ZipStream::write(const QByteArray& data)
{
    auto& s = *state_;
    if (data.isEmpty()) return;
    s.crc = quint32(crc32(s.crc, reinterpret_cast<const Bytef*>(data.constData()), uInt(data.size())));
    s.size += data.size();
    if (s.size > 0xffffffffLL) throw std::runtime_error("the file would be over 4 GB");
    s.pack(data, Z_NO_FLUSH);
}

void ZipStream::end()
{
    auto& s = *state_;
    s.pack({}, Z_FINISH);
    deflateEnd(&s.stream);
    s.open = false;
    QByteArray sizes, tail;
    put32(sizes, s.crc);
    put32(sizes, quint32(s.packed));
    put32(sizes, quint32(s.size));
    put32(tail, 0x08074b50);
    s.put(tail + sizes);
    put32(s.directory, centralMark);
    put16(s.directory, 20);
    s.directory += s.common + sizes;
    put16(s.directory, quint16(s.name.size()));
    for (int i = 0; i < 4; ++i) put16(s.directory, 0);
    put32(s.directory, 0);
    put32(s.directory, quint32(s.offset));
    s.directory += s.name;
    ++s.entries;
}

void ZipStream::finish()
{
    auto& s = *state_;
    const auto start = quint32(s.at);
    QByteArray last = s.directory;
    put32(last, endMark);
    put32(last, 0);
    put16(last, quint16(s.entries));
    put16(last, quint16(s.entries));
    put32(last, quint32(s.directory.size()));
    put32(last, start);
    put16(last, 0);
    s.put(last);
}

QList<ZipEntry> readZipArchive(const QByteArray& archive, qint64 maximumBytes)
{
    constexpr qsizetype endSize = 22, centralSize = 46, localSize = 30;
    qsizetype end = archive.size() - endSize;
    while (end >= 0 && get32(archive, end) != endMark) --end;
    if (end < 0) return {};
    const int count = get16(archive, end + 10);
    qsizetype at = get32(archive, end + 16);
    qint64 total = 0;
    QList<ZipEntry> entries;
    for (int index = 0; index < count; ++index) {
        if (at + centralSize > archive.size() || get32(archive, at) != centralMark) return {};
        const auto method = get16(archive, at + 10);
        const qsizetype packed = get32(archive, at + 20), size = get32(archive, at + 24);
        const qsizetype nameSize = get16(archive, at + 28), extra = get16(archive, at + 30), comment = get16(archive, at + 32);
        const qsizetype local = get32(archive, at + 42);
        total += size;
        if (total > maximumBytes || local + localSize > archive.size() || get32(archive, local) != localMark) return {};
        const qsizetype data = local + localSize + get16(archive, local + 26) + get16(archive, local + 28);
        if (data + packed > archive.size() || at + centralSize + nameSize > archive.size()) return {};
        const auto raw = archive.mid(data, packed);
        const auto content = method == deflated ? inflateRaw(raw, size) : method == 0 ? raw : QByteArray{};
        if (content.size() != size || checksum(content) != get32(archive, at + 16)) return {};
        entries.append({QString::fromUtf8(archive.mid(at + centralSize, nameSize)), content});
        at += centralSize + nameSize + extra + comment;
    }
    return entries;
}

} // namespace pgn::diagnostics
