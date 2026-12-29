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

struct Report {
    QString request, owner, root;
};
struct Range {
    QString start, end;
    std::vector<Report> reports;  // every audited report of this very range
};

// Where the complete lists may be. An empty name is a source this computer does not have.
struct Places {
    QString genesis;
    QString corpusFile;
    QStringList minerRoots;
    QString keptFile;
};

struct Result {
    qint64 audited = 0;   // audited ranges of the chain, each once
    qint64 corpus = 0;    // counted from the extra corpus
    qint64 own = 0;       // counted from the miner of this computer
    qint64 partial = 0;   // some hundredths of the list are here, not all
    qint64 unusable = 0;  // a list is here but cannot be read, or does not agree with its own report
    qint64 gaps = 0;
    Sizes sizes;
    QString corpusError;
    bool cancelled = false;
    qint64 counted() const { return corpus + own; }
};

struct Unusable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// The audited ranges of PGN_NUMBER_LENS_DISCLOSURES_V1, whose rows come in the order of the number line. Two reports of
// the same range are one range. A row that overlaps the range before it without being the same is not a range of the
// grid: counting it could count a gap twice, so it stays out of the lists to read, but still among the audited ones.
struct Audited {
    std::vector<Range> ranges;
    qint64 overlapping = 0;
};
inline Audited auditedRanges(const QJsonObject& snapshot)
{
    Audited out;
    std::map<Integer, std::size_t> at;
    std::vector<std::pair<Integer, Integer>> bounds;
    for (const auto& value : snapshot.value("rows").toArray()) {
        const auto row = value.toObject();
        const Report report{row.value("request").toString(), row.value("owner").toString(), row.value("report_root").toString()};
        const Range range{row.value("start").toString(), row.value("end").toString(), {report}};
        const Integer start(range.start.toStdString()), end(range.end.toStdString());
        if (const auto same = at.find(start); same != at.end() && bounds[same->second].second == end) {
            out.ranges[same->second].reports.push_back(report);
            continue;
        }
        const auto after = at.lower_bound(start);
        if ((after != at.end() && after->first < end) || (after != at.begin() && bounds[std::prev(after)->second].second > start)) {
            ++out.overlapping;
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
// report it was and how many gaps it gave, so that a range is never added twice and the total can be checked.
struct Kept {
    struct Line {
        QByteArray key;
        bool own = false;
        quint32 gaps = 0;
    };
    std::vector<Line> lines;
    Sizes sizes;
};
inline const QByteArray KeptMagic = QByteArrayLiteral("PGN-GAP-COUNTS-1");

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
    for (const auto& line : kept.lines) out << line.key << line.own << line.gaps;
    out << qint32(kept.sizes.size());
    for (const auto& [gap, count] : kept.sizes) out << gap << count;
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
    qint32 lines = 0, sizes = 0;
    in >> chain >> lines;
    if (in.status() != QDataStream::Ok || QString::fromLatin1(chain) != genesis || lines < 0 || lines > plain.size() / 25) return {};
    Kept kept;
    kept.lines.resize(std::size_t(lines));
    qint64 told = 0, summed = 0;
    for (auto& line : kept.lines) {
        in >> line.key >> line.own >> line.gaps;
        told += line.gaps;
    }
    in >> sizes;
    if (in.status() != QDataStream::Ok || sizes < 0 || sizes > plain.size() / 16) return {};
    for (int i = 0; i < sizes; ++i) {
        quint64 gap = 0;
        qint64 count = 0;
        in >> gap >> count;
        if (count <= 0 || !kept.sizes.emplace(gap, count).second) return {};
        summed += count;
    }
    return in.status() == QDataStream::Ok && in.atEnd() && told == summed ? kept : Kept{};
}
}  // namespace detail

// Counts every audited range whose whole list is on this computer. What an earlier count kept is not read again.
// step(done, total) follows the ranges looked at; stop ends the count at the next range, and what was counted is kept.
inline Result count(const Places& places, const QJsonObject& disclosures, const std::atomic_bool* stop = nullptr,
                    const std::function<void(qint64 done, qint64 total)>& step = {})
{
    using namespace detail;
    const auto audited = auditedRanges(disclosures);
    const auto& ranges = audited.ranges;
    Result result;
    result.audited = qint64(ranges.size()) + audited.overlapping;

    // A kept range that is no longer audited (a block left the chain) cannot be taken out of the totals: count again.
    auto kept = unkeep(places.keptFile, places.genesis);
    std::vector<bool> done(ranges.size(), false);
    {
        QHash<QByteArray, std::size_t> known;
        for (std::size_t i = 0; i < ranges.size(); ++i)
            for (const auto& report : ranges[i].reports) known.insert(keyOf(ranges[i], report), i);
        for (const auto& line : kept.lines) {
            const auto at = known.constFind(line.key);
            if (at == known.cend() || done[*at]) {
                kept = {};
                std::fill(done.begin(), done.end(), false);
                break;
            }
            done[*at] = true;
        }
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
        if (done[i] || (!corpus && folders.isEmpty())) continue;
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
            result.partial += partial && !unusable;
            result.unusable += unusable;
            continue;
        }
        for (const auto gap : list.gaps) ++kept.sizes[gap];
        kept.lines.push_back({keyOf(ranges[i], *counted), own, quint32(list.gaps.size())});
        fresh = true;
        if (saved.hasExpired(5000)) {  // closing Horizon loses seconds, not all of it
            keep(places.keptFile, places.genesis, kept);
            fresh = false;
            saved.restart();
        }
    }
    if (fresh) keep(places.keptFile, places.genesis, kept);
    for (const auto& line : kept.lines) {
        ++(line.own ? result.own : result.corpus);
        result.gaps += line.gaps;
    }
    result.sizes = std::move(kept.sizes);
    return result;
}

// What the page draws: channel "gap-counts".
inline QJsonObject packet(const Result& result)
{
    QJsonArray sizes;
    for (const auto& [gap, count] : result.sizes) sizes.append(QJsonArray{qint64(gap), count});
    QJsonObject out{{"channel", "gap-counts"}, {"status", "ready"}, {"schema", "PGN_NUMBER_LENS_GAP_COUNTS_V1"},
                    {"audited", result.audited}, {"counted", result.counted()}, {"corpus", result.corpus}, {"own", result.own},
                    {"partial", result.partial}, {"unusable", result.unusable}, {"gaps", result.gaps}, {"sizes", sizes}};
    if (!result.corpusError.isEmpty()) out.insert("error", result.corpusError.left(300));
    return out;
}

}  // namespace pgn::science::gap_counts
