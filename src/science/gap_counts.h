#pragma once

// How many gaps were found for each gap size, over every audited range whose complete list is on this computer.
//
// The chain publishes only the largest gaps of a range. The complete lists, every gap of merit 21 or more, are kept:
//   - by the extra corpus of a full node (<corpus>/<genesis>/corpus-v1.sqlite3): 100 hundredths per report, each one
//     checked against the chain by the service before it is written there;
//   - by the miner of this computer (tickets/<ticket>/scientific-gaps.jsonl.gz), for its own reports.
//
// The chain says which ranges are audited. A range is counted once, whatever the number of its reports and of the places
// that keep its list, and only when its list is whole: a range that lacks one hundredth is left out and said so.
// Nothing here is a prediction: these are counts. Nothing is written but the small file that keeps them between two starts.
//
// Robert, 29 Dec 2026: the counts of one ticket, of the miner's own tickets, of a completed range of tickets, and of the
// whole project. count() reads the lists once and keeps the counts of each ticket; select() adds up those of one view, and
// ticketPackets() hands the counts of every ticket to a page that adds them up itself.
//
// No UI and no Core dependency. count() blocks (file reads): it belongs on a worker thread.

#include "science/own_reports.h"
#include "storage/sqlite_read.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtEndian>

#include <boost/multiprecision/cpp_int.hpp>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

namespace pgn::science::gap_counts {

using Integer = boost::multiprecision::cpp_int;
using Place = std::array<quint8, 16>;  // a prime as the corpus writes it, big endian: its order is the order of the bytes
using Sizes = std::map<quint64, qint64>;
using TicketSizes = std::vector<std::pair<quint16, quint32>>;  // of one ticket: size, times found, in the order of the sizes

struct Report {
    QString request, owner, root;
};
struct Range {
    QString start, end;
    qint64 number = 0;            // of the ticket on the grid of the chain; 0 when the chain does not tell it
    std::vector<Report> reports;  // every audited report of this very range
};

// Where the complete lists may be. An empty name is a source this computer does not have.
struct Places {
    QString genesis;
    QString corpusFile;
    QStringList minerRoots;
    QString keptFile;
};

// What is known here of one audited range.
struct Ticket {
    enum class List { None, Partial, Unusable, Corpus, Own };  // Partial: some hundredths; Unusable: cannot be read, or disagrees with its report
    qint64 number = 0;
    List list = List::None;
    TicketSizes sizes;
    QString start, owner;  // owner: the script the counted report pays
    bool counted() const { return list == List::Corpus || list == List::Own; }
};

// The tickets of one view, and what was counted in them.
struct Selection {
    qint64 tickets = 0;   // tickets the view asks for: for a range, those of the grid, audited or not
    qint64 audited = 0;   // audited ranges among them, each once
    qint64 corpus = 0;    // counted from the extra corpus
    qint64 own = 0;       // counted from the miner of this computer
    qint64 partial = 0;
    qint64 unusable = 0;
    qint64 gaps = 0;
    Sizes sizes;
    qint64 from = 0, to = 0;  // numbers of the first and the last ticket, for one ticket and for a range
    qint64 counted() const { return corpus + own; }
};

struct Result : Selection {  // the whole project
    std::vector<Ticket> list;   // one per audited range, in the order of the number line
    QString origin, width;      // the grid of the chain; empty when the chain does not tell it
    QString corpusError;
    bool cancelled = false;
};

struct Choice {
    enum class View { Ticket, Own, Range, Project };
    View view = View::Project;
    qint64 from = 0, to = 0;  // 0: the ticket or the range that select() proposes
    QSet<qint64> mine;        // the tickets of this person on the chain, from every computer
};

struct Unusable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// The audited ranges of PGN_NUMBER_LENS_DISCLOSURES_V1, whose rows come in the order of the number line. Two reports of
// the same range are one range. A row that overlaps the range before it without being the same is not a range of the
// grid: counting it could count a gap twice, so it stays out of the lists to read, but still among the audited ones.
struct Audited {
    std::vector<Range> ranges;
    std::vector<qint64> overlapping;  // the numbers of those rows
};
inline Audited auditedRanges(const QJsonObject& snapshot)
{
    Audited out;
    std::map<Integer, std::size_t> at;
    std::vector<std::pair<Integer, Integer>> bounds;
    // The number a row lacks is its place on the grid.
    static const QRegularExpression digits(QStringLiteral("\\A[0-9]{1,40}\\z"));
    const auto exact = [&](const char* key) { const auto text = snapshot.value(QLatin1String(key)).toString(); return digits.match(text).hasMatch() ? Integer(text.toStdString()) : Integer(0); };
    const Integer origin = exact("range_origin"), width = exact("ticket_width");
    for (const auto& value : snapshot.value("rows").toArray()) {
        const auto row = value.toObject();
        const Report report{row.value("request").toString(), row.value("owner").toString(), row.value("report_root").toString()};
        Range range{row.value("start").toString(), row.value("end").toString(), row.value("ticket_number").toString().toLongLong(), {report}};
        const Integer start(range.start.toStdString()), end(range.end.toStdString());
        if (range.number <= 0) range.number = width > 0 && start >= origin && (start - origin) % width == 0 && end - start == width ? qint64((start - origin) / width) + 1 : 0;
        if (const auto same = at.find(start); same != at.end() && bounds[same->second].second == end) {
            out.ranges[same->second].reports.push_back(report);
            continue;
        }
        const auto after = at.lower_bound(start);
        if ((after != at.end() && after->first < end) || (after != at.begin() && bounds[std::prev(after)->second].second > start)) {
            out.overlapping.push_back(range.number);
            continue;
        }
        at.emplace(start, out.ranges.size());
        bounds.emplace_back(start, end);
        out.ranges.push_back(range);
    }
    return out;
}

namespace detail {
inline constexpr int Hundredths = 100;
inline constexpr qint64 MaxArchive = 64 * 1024 * 1024;   // bounds of horizon_scientific_gaps.py
inline constexpr qsizetype MaxPlain = 256 * 1024 * 1024;
inline constexpr qint64 MaxReceipt = 16384;              // bound of compact_report_files.py

inline Place place(const Integer& value)
{
    if (value < 0 || value >> 128 != 0) throw Unusable("a place leaves the 128-bit domain");
    Place out{};
    Integer rest = value;
    for (int i = 15; i >= 0; --i, rest >>= 8) out[std::size_t(i)] = static_cast<quint8>(static_cast<unsigned>(rest & 0xff));
    return out;
}

// The 101 bounds of the hundredths of a range, as gap_witness.centile_bounds cuts them.
inline std::vector<Place> bounds(const Range& range)
{
    const Integer start(range.start.toStdString()), end(range.end.toStdString()), width = end - start;
    if (start < 2 || width <= 0) throw Unusable("impossible range");
    std::vector<Place> out;
    out.reserve(Hundredths + 1);
    for (int i = 0; i <= Hundredths; ++i) out.push_back(place(start + width * i / Hundredths));
    return out;
}

// Sizes a list of merit 21 can hold around there. SQLite does not notice a byte that changed in a value: such a byte would
// draw a bar at a size nobody found. No known gap reaches merit 42.
struct Sane {
    double least, most;
    explicit Sane(const Range& range)
    {
        const double ln = std::log(Integer(range.start.toStdString()).convert_to<double>());
        least = 20.99 * ln;
        most = 100 * ln;
    }
    bool operator()(quint64 gap) const { return gap % 2 == 0 && double(gap) >= least && double(gap) <= most; }
};

struct List {
    std::vector<quint64> gaps;
    std::array<qint64, Hundredths> counts{};
};

// Gaps of one hundredth: 24 bytes each, the lower prime then the size, in strict order inside its bounds.
inline void unpack(QByteArrayView bytes, const Place& from, const Place& to, const Sane& sane, std::vector<quint64>& out)
{
    if (bytes.size() % 24) throw Unusable("truncated list");
    const auto* at = reinterpret_cast<const quint8*>(bytes.data());
    const quint8* before = nullptr;
    for (qsizetype i = 0; i < bytes.size(); i += 24, at += 24) {
        const auto gap = qFromBigEndian<quint64>(at + 16);
        if (std::memcmp(at, from.data(), 16) < 0 || std::memcmp(at, to.data(), 16) >= 0 ||
            (before && std::memcmp(before, at, 16) >= 0) || !sane(gap))
            throw Unusable("a gap is out of its place");
        out.push_back(gap);
        before = at;
    }
}

class Corpus {
public:
    explicit Corpus(const QString& file) : m_file(file),
        m_reports(m_file.db, "SELECT id, owner, a2 FROM reports WHERE physical_request=?"),
        m_lists(m_file.db, "SELECT centile, gaps FROM centiles WHERE report=? ORDER BY centile") {}

    enum class Found { Nothing, Partial, Whole };
    // The whole list of one audited report, or how much of it is here. Throws Unusable for a list that cannot be trusted.
    Found read(const Range& range, const Report& report, List& list)
    {
        std::vector<qint64> ids;
        {
            const Reset again{m_reports.value};
            m_reports.text(1, report.request);
            while (m_reports.step() == SQLITE_ROW) {
                const auto id = sqlite3_column_int64(m_reports.value, 0);
                // Several reports may answer one request. The one the chain shows first, or another one the service
                // found audited on this chain.
                if (m_reports.text(1) == report.owner && m_reports.text(2) == report.root) ids.insert(ids.begin(), id);
                else if (linked(id)) ids.push_back(id);
            }
        }
        auto found = Found::Nothing;
        std::optional<Unusable> bad;
        for (const auto id : ids) {
            try {
                const auto here = readList(range, id, list);
                if (here == Found::Whole) return here;
                found = std::max(found, here);
            } catch (const Unusable& why) {
                bad = why;
            }
        }
        if (bad) throw *bad;
        return found;
    }

private:
    struct Reset {
        sqlite3_stmt* statement;
        ~Reset() { sqlite3_reset(statement); }
    };
    // Read once, and only when a request has another report than the one the chain shows first: this table has no index.
    bool linked(qint64 id)
    {
        if (!m_linked) {
            m_linked.emplace();
            storage::ReadStatement all(m_file.db, "SELECT DISTINCT report FROM chain_links");
            while (all.step() == SQLITE_ROW) m_linked->insert(sqlite3_column_int64(all.value, 0));
        }
        return m_linked->contains(id);
    }
    Found readList(const Range& range, qint64 id, List& list)
    {
        const Reset again{m_lists.value};
        m_lists.integer(1, id);
        const auto edges = bounds(range);
        const Sane sane(range);
        list = {};
        int read = 0;
        while (m_lists.step() == SQLITE_ROW) {
            const auto at = sqlite3_column_int64(m_lists.value, 0);
            if (at < 0 || at >= Hundredths) throw Unusable("unknown hundredth");
            const auto before = list.gaps.size();
            // An empty list is a list: that hundredth was searched and holds no such gap.
            const auto* bytes = static_cast<const char*>(sqlite3_column_blob(m_lists.value, 1));
            const auto size = sqlite3_column_bytes(m_lists.value, 1);
            if (size) unpack(QByteArrayView(bytes, size), edges[std::size_t(at)], edges[std::size_t(at) + 1], sane, list.gaps);
            list.counts[std::size_t(at)] = qint64(list.gaps.size() - before);
            ++read;
        }
        return read == Hundredths ? Found::Whole : read ? Found::Partial : Found::Nothing;
    }

    storage::ReadOnlyDatabase m_file;
    storage::ReadStatement m_reports, m_lists;
    std::optional<QSet<qint64>> m_linked;
};

inline QByteArray gunzip(const QByteArray& packed)
{
    z_stream stream{};
    if (inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK) throw Unusable("no memory to read a list");
    const struct Close {
        z_stream* stream;
        ~Close() { inflateEnd(stream); }
    } close{&stream};
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(packed.constData()));
    stream.avail_in = uInt(packed.size());
    QByteArray out, block(256 * 1024, Qt::Uninitialized);
    for (int state = Z_OK; state != Z_STREAM_END;) {
        stream.next_out = reinterpret_cast<Bytef*>(block.data());
        stream.avail_out = uInt(block.size());
        state = inflate(&stream, Z_NO_FLUSH);
        const auto got = block.size() - qsizetype(stream.avail_out);
        if ((state != Z_OK && state != Z_STREAM_END) || (state == Z_OK && !got)) throw Unusable("damaged archive");
        if (out.size() + got > MaxPlain) throw Unusable("oversized archive");
        out.append(block.constData(), got);
    }
    if (stream.avail_in) throw Unusable("damaged archive");
    return out;
}

inline QByteArray readFile(const QString& path, qint64 most)
{
    const QFileInfo info(path);
    QFile file(path);
    if (info.isSymLink() || !info.isFile() || info.size() > most || !file.open(QIODevice::ReadOnly)) throw Unusable("unreadable file");
    const auto bytes = file.read(most + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() > most) throw Unusable("unreadable file");
    return bytes;
}

inline QJsonValue json(const QByteArray& line)
{
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(line, &error);
    if (error.error != QJsonParseError::NoError) throw Unusable("damaged line");
    return document.isArray() ? QJsonValue(document.array()) : QJsonValue(document.object());
}

// The name the miner gives to the folder of a request: self_reservations.native_ticket_id.
inline QString ticketFolder(const QString& request)
{
    const auto sha = [](const QByteArray& bytes) { return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256); };
    const auto tag = sha("PGN/TICKET-LANE-TICKET/1");
    auto wire = QByteArray::fromHex(request.toLatin1());
    std::reverse(wire.begin(), wire.end());
    return QString::fromLatin1(sha(sha(tag + tag + wire)).toHex());
}

// The folders of a miner that hold tickets, as extra_corpus_verification.local_ticket_roots finds them.
inline QStringList ticketRoots(const QStringList& roots)
{
    QStringList out;
    const auto plain = [](const QFileInfo& info) { return info.isDir() && !info.isSymLink() && !info.isJunction(); };
    const auto children = [&](const QString& parent) {
        QStringList found;
        if (plain(QFileInfo(parent)))
            for (const auto& child : QDir(parent).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
                if (plain(child)) found.append(child.absoluteFilePath());
        return found;
    };
    const auto add = [&](const QString& folder) {
        if (plain(QFileInfo(folder + "/tickets")) && !out.contains(folder)) out.append(folder);
    };
    static const QRegularExpression worker(QStringLiteral("/worker-[1-9][0-9]?\\z"));
    for (const auto& given : roots) {
        if (given.isEmpty() || !plain(QFileInfo(given))) continue;
        const auto root = QFileInfo(given).absoluteFilePath();
        add(root);
        for (const auto& child : children(root))
            if (worker.match(child).hasMatch()) add(child);
        for (const auto& child : children(root + "/cpu")) add(child);
        for (const auto& card : children(root + "/gpu"))
            for (const auto& child : children(card)) add(child);
    }
    return out;
}

// The complete list the miner of this computer kept of its own report. Checked against the counts that report sealed.
inline List readOwn(const QString& root, const QString& ticket, const Range& range, const Report& report, const QString& genesis)
{
    const QString folder = root + "/tickets/" + ticket;
    if (const QFileInfo info(folder); info.isSymLink() || info.isJunction()) throw Unusable("linked folder");
    OwnReport sealed;
    try {
        sealed = own_reports_detail::parse(json(readFile(folder + "/network-report.json", own_reports_detail::MaxReportBytes)).toObject(),
                                           ticket, genesis);
    } catch (const own_reports_detail::Invalid& why) {
        throw Unusable(why.what());
    }
    if (sealed.request != report.request || sealed.start != range.start || sealed.end != range.end) throw Unusable("another range");
    // The chain holds the root itself, or the root of the short report whose receipt names this one.
    if (sealed.reportRoot != report.root) {
        const auto receipt = json(readFile(root + "/compact-audits/" + report.request + ".json", MaxReceipt)).toObject();
        if (receipt.value("genesis") != genesis || receipt.value("request") != report.request || receipt.value("owner") != report.owner ||
            receipt.value("report_root") != sealed.reportRoot || receipt.value("ticket") != ticket)
            throw Unusable("not the audited report");
    }

    const auto plain = gunzip(readFile(folder + "/scientific-gaps.jsonl.gz", MaxArchive));
    qsizetype at = 0;
    const auto line = [&]() -> QByteArray {
        const auto end = plain.indexOf('\n', at);
        if (end < 0) throw Unusable("the list ends too early");
        const auto out = plain.mid(at, end - at);
        at = end + 1;
        return out;
    };
    const auto head = json(line()).toObject();
    if (head.value("schema") != "PGN_LOCAL_SCIENTIFIC_GAPS_V1" || head.value("ticket_id") != ticket ||
        head.value("start") != range.start || head.value("end") != range.end)
        throw Unusable("another list");
    if (head.value("collection_policy").toObject().value("policy_id") != "POINTWISE_RETAINED_MERIT_21")
        throw Unusable("kept under another rule than merit 21");
    const auto edges = bounds(range);
    const Sane sane(range);
    List list;
    std::size_t hundredth = 0;
    std::optional<Place> before;
    for (qint64 rows = 0;; ++rows) {
        const auto value = json(line());
        if (value.isObject()) {
            if (value.toObject().value("records").toInteger(-1) != rows || at != plain.size()) throw Unusable("the list is incomplete");
            break;
        }
        const auto row = value.toArray();
        if (row.size() != 8) throw Unusable("damaged line");
        const Integer lower = own_reports_detail::decimal(row.at(0), "damaged line"), upper = own_reports_detail::decimal(row.at(1), "damaged line");
        const auto gap = row.at(2).toInteger(-1);
        const auto here = place(lower);
        if (upper - lower != gap || here < edges.front() || here >= edges.back() || (before && *before >= here)) throw Unusable("a gap is out of its place");
        before = here;
        if (row.at(5).toInteger(0) != 1 || row.at(6).toInteger(0) != 1) continue;  // seen, but not one of the counted gaps
        if (!sane(quint64(gap))) throw Unusable("a gap is out of its place");
        while (here >= edges[hundredth + 1]) ++hundredth;
        ++list.counts[hundredth];
        list.gaps.push_back(quint64(gap));
    }
    for (int i = 0; i < Hundredths; ++i)
        if (sealed.counts.at(i) != QString::number(list.counts[std::size_t(i)])) throw Unusable("the list and its report do not count the same gaps");
    return list;
}

// What was counted, kept between two starts: magic, SHA-256 of the body, compressed body. One line per range says which
// report it was and how many gaps of each size it gave, so that a range is never added twice.
struct Kept {
    struct Line {
        QByteArray key;
        bool own = false;
        TicketSizes sizes;
    };
    std::vector<Line> lines;
};
inline const QByteArray KeptMagic = QByteArrayLiteral("PGN-GAP-COUNTS-2");

inline TicketSizes bySize(std::vector<quint64> gaps)
{
    std::sort(gaps.begin(), gaps.end());
    TicketSizes out;
    for (const auto gap : gaps) {
        if (gap > 0xffff) throw Unusable("a gap is out of its place");
        if (out.empty() || out.back().first != gap) out.emplace_back(quint16(gap), 0);
        ++out.back().second;
    }
    return out;
}

inline QByteArray keyOf(const Range& range, const Report& report)
{
    return QCryptographicHash::hash(QStringList{range.start, range.end, report.request, report.owner, report.root}.join('|').toUtf8(),
                                    QCryptographicHash::Sha256).left(16);
}

inline bool keep(const QString& path, const QString& genesis, const Kept& kept)
{
    if (path.isEmpty()) return false;
    QByteArray body;
    QDataStream out(&body, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << genesis.toLatin1() << qint32(kept.lines.size());
    for (const auto& line : kept.lines) {
        out << line.key << line.own << quint16(line.sizes.size());
        for (const auto& [gap, times] : line.sizes) out << gap << times;
    }
    body = qCompress(body, 1);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    const auto bytes = KeptMagic + QCryptographicHash::hash(body, QCryptographicHash::Sha256) + body;
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

// Anything unexpected gives nothing at all: the lists are then read again.
inline Kept unkeep(const QString& path, const QString& genesis)
{
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly)) return {};
    const auto whole = file.read(MaxArchive + 1);
    const auto body = whole.mid(KeptMagic.size() + 32);
    if (whole.size() > MaxArchive || !whole.startsWith(KeptMagic) || body.size() < 5 ||
        whole.mid(KeptMagic.size(), 32) != QCryptographicHash::hash(body, QCryptographicHash::Sha256)) return {};
    const auto plain = qUncompress(body);
    QDataStream in(plain);
    in.setVersion(QDataStream::Qt_6_0);
    QByteArray chain;
    qint32 lines = 0;
    in >> chain >> lines;
    if (in.status() != QDataStream::Ok || QString::fromLatin1(chain) != genesis || lines < 0 || lines > plain.size() / 23) return {};
    Kept kept;
    kept.lines.resize(std::size_t(lines));
    for (auto& line : kept.lines) {
        quint16 sizes = 0;
        in >> line.key >> line.own >> sizes;
        if (in.status() != QDataStream::Ok) return {};
        line.sizes.resize(sizes);
        quint32 before = 0;
        for (auto& [gap, times] : line.sizes) {
            in >> gap >> times;
            if (gap <= before || !times) return {};
            before = gap;
        }
    }
    return in.status() == QDataStream::Ok && in.atEnd() ? kept : Kept{};
}
}  // namespace detail

// The tickets of one view. A ticket whose list is not here is among the audited ones and gives no gap: the caller says how
// many are counted out of how many. Fast enough for a click: it reads no file.
inline Selection select(const Result& all, const Choice& choice)
{
    using View = Choice::View;
    Selection out;
    if (choice.view == View::Project) out.tickets = qint64(all.list.size());
    if (choice.view == View::Own) out.tickets = choice.mine.size();
    if (choice.view == View::Ticket) {
        // Proposed: the last ticket counted here, or the last audited one.
        qint64 audited = 0, counted = 0;
        for (const auto& ticket : all.list) {
            audited = std::max(audited, ticket.number);
            if (ticket.counted()) counted = std::max(counted, ticket.number);
        }
        out.from = out.to = choice.from ? choice.from : counted ? counted : audited;
        out.tickets = out.from > 0;
    }
    if (choice.view == View::Range) {
        out.from = choice.from;
        out.to = choice.to;
        if (!out.from || !out.to) {  // proposed: the longest range whose tickets are all audited
            std::vector<qint64> numbers;
            for (const auto& ticket : all.list) if (ticket.number > 0) numbers.push_back(ticket.number);
            std::sort(numbers.begin(), numbers.end());
            numbers.erase(std::unique(numbers.begin(), numbers.end()), numbers.end());
            qint64 first = 0, last = 0;
            for (std::size_t i = 0, start = 0; i < numbers.size(); ++i) {
                if (i && numbers[i] != numbers[i - 1] + 1) start = i;
                if (!first || numbers[i] - numbers[start] > last - first) first = numbers[start], last = numbers[i];
            }
            if (!out.from) out.from = out.to && out.to < first ? out.to : first;
            if (!out.to) out.to = std::max(out.from, last);
        }
        out.tickets = out.from > 0 && out.to >= out.from ? out.to - out.from + 1 : 0;
    }
    std::vector<qint64> times(0x10000, 0);
    for (const auto& ticket : all.list) {
        const bool here = choice.view == View::Project || (choice.view == View::Own ? choice.mine.contains(ticket.number) && ticket.number > 0
                                                                                  : ticket.number > 0 && ticket.number >= out.from && ticket.number <= out.to);
        if (!here) continue;
        ++out.audited;
        out.partial += ticket.list == Ticket::List::Partial;
        out.unusable += ticket.list == Ticket::List::Unusable;
        out.corpus += ticket.list == Ticket::List::Corpus;
        out.own += ticket.list == Ticket::List::Own;
        for (const auto& [gap, n] : ticket.sizes) {
            times[gap] += n;
            out.gaps += n;
        }
    }
    for (std::size_t gap = 0; gap < times.size(); ++gap)
        if (times[gap]) out.sizes.emplace_hint(out.sizes.end(), gap, times[gap]);
    return out;
}

// Reads the list of every audited range whose whole list is on this computer. What an earlier count kept is not read again.
// step(done, total) follows the ranges looked at; stop ends the count at the next range, and what was counted is kept.
inline Result count(const Places& places, const QJsonObject& disclosures, const std::atomic_bool* stop = nullptr,
                    const std::function<void(qint64 done, qint64 total)>& step = {})
{
    using namespace detail;
    const auto audited = auditedRanges(disclosures);
    const auto& ranges = audited.ranges;
    Result result;
    result.origin = disclosures.value("range_origin").toString();
    result.width = disclosures.value("ticket_width").toString();
    for (const auto& range : ranges) result.list.push_back({range.number, Ticket::List::None, {}, range.start, {}});

    // A kept range that is no longer audited (a block left the chain) is forgotten.
    auto kept = unkeep(places.keptFile, places.genesis);
    const auto take = [&](std::size_t at, const Kept::Line& line, const Report& report) {
        result.list[at].list = line.own ? Ticket::List::Own : Ticket::List::Corpus;
        result.list[at].sizes = line.sizes;
        result.list[at].owner = report.owner;
    };
    {
        QHash<QByteArray, std::pair<std::size_t, const Report*>> known;
        for (std::size_t i = 0; i < ranges.size(); ++i)
            for (const auto& report : ranges[i].reports) known.insert(keyOf(ranges[i], report), {i, &report});
        std::erase_if(kept.lines, [&](const Kept::Line& line) {
            const auto at = known.constFind(line.key);
            if (at == known.cend() || result.list[at->first].counted()) return true;
            take(at->first, line, *at->second);
            return false;
        });
    }

    std::unique_ptr<Corpus> corpus;
    if (!places.corpusFile.isEmpty() && QFileInfo(places.corpusFile).isFile()) {
        try {
            corpus = std::make_unique<Corpus>(places.corpusFile);
        } catch (const std::exception& why) {
            result.corpusError = QString::fromUtf8(why.what());
        }
    }
    const auto roots = ticketRoots(places.minerRoots);
    QHash<QString, QStringList> folders;  // ticket folder name -> the roots that have it
    for (const auto& root : roots)
        for (const auto& name : QDir(root + "/tickets").entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) folders[name].append(root);

    bool fresh = false;
    QElapsedTimer saved, told;
    saved.start();
    told.start();
    for (std::size_t i = 0; i < ranges.size(); ++i) {
        if (stop && stop->load()) {
            result.cancelled = true;
            break;
        }
        if (step && told.hasExpired(200)) {
            step(qint64(i), qint64(ranges.size()));
            told.restart();
        }
        if (result.list[i].counted() || (!corpus && folders.isEmpty())) continue;
        List list;
        const Report* counted = nullptr;
        bool own = false, partial = false, unusable = false;
        for (const auto& report : ranges[i].reports) {
            if (!corpus) break;
            try {
                const auto found = corpus->read(ranges[i], report, list);
                if (found == Corpus::Found::Whole) {
                    counted = &report;
                    break;
                }
                partial = partial || found == Corpus::Found::Partial;
            } catch (const Unusable&) {
                unusable = true;
            } catch (const std::exception& why) {  // SQLite refuses a damaged page: the other ranges may still be read
                unusable = true;
                result.corpusError = QString::fromUtf8(why.what());
            }
        }
        for (const auto& report : ranges[i].reports) {
            if (counted) break;
            const auto ticket = ticketFolder(report.request);
            for (const auto& root : folders.value(ticket)) {
                if (!QFileInfo::exists(root + "/tickets/" + ticket + "/scientific-gaps.jsonl.gz")) continue;  // still being archived
                try {
                    list = readOwn(root, ticket, ranges[i], report, places.genesis);
                    counted = &report;
                    own = true;
                    break;
                } catch (const std::exception&) {
                    unusable = true;
                }
            }
        }
        if (!counted) {
            if (partial || unusable) result.list[i].list = unusable ? Ticket::List::Unusable : Ticket::List::Partial;
            continue;
        }
        kept.lines.push_back({keyOf(ranges[i], *counted), own, bySize(std::move(list.gaps))});
        take(i, kept.lines.back(), *counted);
        fresh = true;
        if (saved.hasExpired(5000)) {  // closing Horizon loses seconds, not all of it
            keep(places.keptFile, places.genesis, kept);
            fresh = false;
            saved.restart();
        }
    }
    if (fresh) keep(places.keptFile, places.genesis, kept);
    // Audited, but never read: counting them could count a gap twice.
    for (const auto number : audited.overlapping) result.list.push_back({number, Ticket::List::None, {}, {}, {}});
    static_cast<Selection&>(result) = select(result, {});
    return result;
}

// What the page draws: channel "gap-counts".
inline QJsonObject packet(const Selection& result, const QString& corpusError = {})
{
    QJsonArray sizes;
    for (const auto& [gap, count] : result.sizes) sizes.append(QJsonArray{qint64(gap), count});
    QJsonObject out{{"channel", "gap-counts"}, {"status", "ready"}, {"schema", "PGN_NUMBER_LENS_GAP_COUNTS_V1"},
                    {"tickets", result.tickets}, {"from", result.from}, {"to", result.to},
                    {"audited", result.audited}, {"counted", result.counted()}, {"corpus", result.corpus}, {"own", result.own},
                    {"partial", result.partial}, {"unusable", result.unusable}, {"gaps", result.gaps}, {"sizes", sizes}};
    if (!corpusError.isEmpty()) out.insert("error", corpusError.left(300));
    return out;
}

// Numbers as runs: first number, how many follow each other, and so on. Each number once; 0 is no number.
inline QJsonArray runs(std::vector<qint64> numbers)
{
    std::sort(numbers.begin(), numbers.end());
    numbers.erase(std::unique(numbers.begin(), numbers.end()), numbers.end());
    QJsonArray out;
    for (std::size_t i = 0, first = 0; i < numbers.size(); ++i) {
        if (numbers[i] <= 0) { first = i + 1; continue; }
        if (i + 1 < numbers.size() && numbers[i + 1] == numbers[i] + 1) continue;
        out.append(numbers[first]);
        out.append(qint64(i - first + 1));
        first = i + 1;
    }
    return out;
}

// The counts of each counted ticket, for a page that adds up any view itself: channel "gap-tickets".
//
// Every packet is read alone, and all those of one generation together make one state:
//   reset     true: this generation replaces what the page holds; false: its tickets are added to it
//   gaps, counted, audited, off_grid, runs     of the whole project once this generation is in; runs: the audited tickets,
//             so that the page says how many exist in any range; off_grid: audited ones that have no number
//   origin, width     ticket n starts at origin + (n - 1) * width
//   owners    the scripts the tickets of this packet name
//   data      base64 of the tickets. Whole numbers are written 7 bits at a time, the lowest first, the top bit of a byte
//             saying that another one follows. For each ticket: 0 and its number less that of the ticket before it in this
//             packet, or, for a ticket that is not on the grid, 1, its number or 0, the length of its start and its digits;
//             then its owner, how many sizes it has, and for each size half of (size less the one before) and its count.
// before: the last state the page holds whole, or none. Nothing is sent when nothing changed.
inline QList<QJsonObject> ticketPackets(const Result& now, const Result* before, int generation, qsizetype most = 190 * 1024)
{
    const auto number = [](QByteArray& out, quint64 value) {
        for (; value >= 128; value >>= 7) out.append(char(value | 128));
        out.append(char(value));
    };
    std::vector<qint64> audited;
    qint64 offGrid = 0;
    for (const auto& ticket : now.list) {
        audited.push_back(ticket.number);
        offGrid += ticket.number <= 0;
    }
    QJsonObject head{{"channel", "gap-tickets"}, {"status", "ready"}, {"schema", "PGN_NUMBER_LENS_GAP_TICKETS_V1"}, {"generation", generation},
                     {"origin", now.origin}, {"width", now.width}, {"gaps", now.gaps}, {"counted", now.counted()}, {"audited", now.audited},
                     {"off_grid", offGrid}, {"runs", runs(std::move(audited))}};
    if (!now.corpusError.isEmpty()) head.insert("error", now.corpusError.left(300));

    // Only what is new, unless a ticket the page holds is gone or has changed.
    QHash<QString, const Ticket*> held;
    if (before) for (const auto& ticket : before->list) if (ticket.counted()) held.insert(ticket.start, &ticket);
    std::vector<const Ticket*> tickets;
    qsizetype same = 0;
    for (const auto& ticket : now.list) {
        if (!ticket.counted()) continue;
        const auto* known = held.value(ticket.start);
        if (known && known->number == ticket.number && known->owner == ticket.owner && known->sizes == ticket.sizes) ++same;
        else tickets.push_back(&ticket);
    }
    const bool reset = !before || same != held.size() || before->origin != now.origin || before->width != now.width;
    if (reset) {
        tickets.clear();
        for (const auto& ticket : now.list) if (ticket.counted()) tickets.push_back(&ticket);
    } else if (tickets.empty() && before->list.size() == now.list.size() && before->corpusError == now.corpusError &&
               std::equal(now.list.begin(), now.list.end(), before->list.begin(), [](const Ticket& a, const Ticket& b) { return a.number == b.number; })) {
        return {};
    }
    head.insert("reset", reset);

    static const QRegularExpression digits(QStringLiteral("\\A[0-9]{1,40}\\z"));
    const bool grid = digits.match(now.origin).hasMatch() && digits.match(now.width).hasMatch();
    const Integer origin(grid ? now.origin.toStdString() : "0"), width(grid ? now.width.toStdString() : "0");
    QList<QJsonObject> packets;
    QByteArray data;
    QStringList owners;
    qint64 last = 0;
    const auto close = [&] {
        auto packet = head;
        packet.insert("owners", QJsonArray::fromStringList(owners));
        packet.insert("data", QString::fromLatin1(data.toBase64()));
        packets.append(packet);
        data.clear();
        owners.clear();
        last = 0;
    };
    for (const auto* ticket : tickets) {
        if (data.size() * 4 / 3 > most) close();
        if (grid && ticket->number > last && Integer(ticket->start.toStdString()) == origin + width * (ticket->number - 1)) {
            number(data, 0);
            number(data, quint64(ticket->number - last));
            last = ticket->number;
        } else {
            const auto start = ticket->start.toLatin1();
            number(data, 1);
            number(data, quint64(std::max<qint64>(0, ticket->number)));
            number(data, quint64(start.size()));
            data.append(start);
        }
        auto owner = owners.indexOf(ticket->owner);
        if (owner < 0) owner = owners.size(), owners.append(ticket->owner);
        number(data, quint64(owner));
        number(data, ticket->sizes.size());
        quint16 size = 0;
        for (const auto& [gap, times] : ticket->sizes) {
            number(data, quint64(gap - size) / 2);  // every size is even
            number(data, times);
            size = gap;
        }
    }
    close();
    for (qsizetype i = 0; i < packets.size(); ++i) {
        packets[i].insert("page", int(i));
        packets[i].insert("pages", int(packets.size()));
    }
    return packets;
}

// Which tickets are those of this person, from every computer and address: channel "gap-tickets-own". It travels apart, since
// it can change while no list does. mine: none when nobody knows yet who this person is on the chain.
inline QJsonObject ownPacket(const Result& all, const std::optional<QSet<qint64>>& mine)
{
    QJsonObject out{{"channel", "gap-tickets-own"}, {"status", mine ? "ready" : "unknown"}};
    if (!mine) return out;
    const auto own = select(all, {Choice::View::Own, 0, 0, *mine});
    std::vector<qint64> numbers;
    for (const auto& ticket : all.list) if (mine->contains(ticket.number)) numbers.push_back(ticket.number);
    out.insert("audited", own.audited);
    out.insert("counted", own.counted());
    out.insert("gaps", own.gaps);
    out.insert("runs", runs(std::move(numbers)));
    return out;
}

}  // namespace pgn::science::gap_counts
