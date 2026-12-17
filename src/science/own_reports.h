#pragma once

// This machine's own range reports, as its miner sealed them.
//
// Each completed ticket keeps <mining state>/tickets/<ticket>/network-report.json:
// the report body (range, the 100 retained pairs, 100 counts) and its
// report_root, the SHA-256 of the body. On the archive-free Gold chain only
// that root is published; the body stays on this machine. So everything read
// here is shown locally, labelled OwnReportLabel, and never sent anywhere:
// not into a corpus, not into a network request.
//
// The project may decide that such unpublished data must not be shown at all:
// OwnReportPolicy::showUnpublished is that single switch.
//
// No UI and no Core dependency. readOwnReports() blocks (file reads and
// hashing); OwnReportRead runs it on a worker thread, then compares each
// root with the one the chain holds, through a lookup the caller provides.

#include "own_report_page.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>
#include <QtConcurrent/QtConcurrentRun>

#include <boost/multiprecision/cpp_int.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <utility>

namespace pgn::science {

inline const QString OwnReportLabel = QStringLiteral("Your report · not published on the chain");

// Single-use continuation. The worker hands the iterator to its successor
// without keeping a handle per page or enumerating the directory again.
struct OwnReportCursor {
    QString folder, genesis;
    quint64 page = 1;
    std::unique_ptr<QDirIterator> entries;
    std::atomic_bool used{false};
};

struct OwnReportPolicy {
    bool showUnpublished = true;  // false hides every own report body
    std::shared_ptr<OwnReportCursor> resume{};
};

struct OwnGap {
    QString lower, upper;  // exact decimal primes
    quint64 gap = 0;
};

struct OwnReport {
    enum class OnChain { Unchecked, Confirmed, Pending, Differs, Absent };
    QString ticket, request, reportRoot;
    QString start, end, positions;  // exact decimals, end - start == positions
    QVector<OwnGap> best;           // the retained pairs, at most 100
    QStringList counts;             // the 100 counts of the report
    QString countTotal;             // their sum: gaps the report declares
    QString targetNumerator, targetDenominator;
    OnChain onChain = OnChain::Unchecked;
    int chainHeight = -1;           // block that registered the report, when confirmed
};

struct OwnReportScan {
    QVector<OwnReport> reports;  // by ticket folder name
    QStringList skipped;         // "<ticket>: why", for files that are not a valid own report
    bool hidden = false;         // the policy hides own report bodies
    bool cancelled = false;
    quint64 page = 1;
    std::shared_ptr<OwnReportCursor> next{};
};

namespace own_reports_detail {
inline constexpr qint64 MaxReportBytes = 65537;  // the miner's own bound for this file
inline constexpr int RetainedPairs = 100;

struct Invalid : std::runtime_error {
    using std::runtime_error::runtime_error;
};

inline bool hash(const QJsonValue& value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    return value.isString() && pattern.match(value.toString()).hasMatch() && value.toString() != QString(64, '0');
}

inline boost::multiprecision::cpp_int decimal(const QJsonValue& value, const char* what)
{
    static const QRegularExpression pattern(QStringLiteral("\\A(0|[1-9][0-9]{0,39})\\z"));
    if (!value.isString() || !pattern.match(value.toString()).hasMatch()) throw Invalid(what);
    return boost::multiprecision::cpp_int(value.toString().toStdString());
}

inline QString text(const boost::multiprecision::cpp_int& value) { return QString::fromStdString(value.str()); }

// Checks one sealed report; throws Invalid with the reason.
inline OwnReport parse(const QJsonObject& sealed, const QString& folderTicket, const QString& genesis)
{
    using boost::multiprecision::cpp_int;
    const auto body = sealed.value("body").toObject();
    const auto computed = body.value("computed").toObject();
    if (sealed.value("scientific_accepted") != QJsonValue(false) || !hash(sealed.value("report_root")))
        throw Invalid("not a sealed report");
    if (body.value("schema") != "PGN_NETWORK_RANGE_REPORT_V1" || computed.value("schema") != "PGN_HORIZON_COMPUTED_REPORT_V1")
        throw Invalid("unknown report format");
    if (body.value("genesis") != genesis) throw Invalid("another chain");
    if (!hash(body.value("request_id")) || body.value("issue_context") != body.value("request_id"))
        throw Invalid("no valid request");
    if (body.value("ticket") != folderTicket || computed.value("ticket_id") != folderTicket)
        throw Invalid("ticket differs from its folder");
    // The root seals the body: SHA-256 of its compact form with sorted keys.
    const auto canonical = QJsonDocument(body).toJson(QJsonDocument::Compact);
    if (QString::fromLatin1(QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex()) !=
        sealed.value("report_root").toString())
        throw Invalid("report_root does not match the body");

    OwnReport report;
    report.ticket = folderTicket;
    report.request = body.value("request_id").toString();
    report.reportRoot = sealed.value("report_root").toString();
    const auto start = decimal(computed.value("start"), "invalid start");
    const auto end = decimal(computed.value("end"), "invalid end");
    const auto positions = decimal(computed.value("positions"), "invalid positions");
    if (positions <= 0 || end - start != positions) throw Invalid("range and positions differ");
    report.start = text(start);
    report.end = text(end);
    report.positions = text(positions);
    report.targetNumerator = body.value("target_numerator").toString();
    report.targetDenominator = body.value("target_denominator").toString();

    const auto counts = computed.value("counts").toArray();
    if (counts.size() != RetainedPairs) throw Invalid("a report has 100 counts");
    cpp_int total = 0;
    for (const auto& count : counts) {
        const auto value = decimal(count, "invalid count");
        total += value;
        report.counts.append(text(value));
    }
    report.countTotal = text(total);

    const auto best = computed.value("best").toArray();
    if (best.size() > RetainedPairs || total < best.size()) throw Invalid("more retained pairs than counted gaps");
    QSet<QString> lowers;
    for (const auto& item : best) {
        const auto row = item.toObject();
        const auto lower = decimal(row.value("lower_prime"), "invalid lower prime");
        const auto upper = decimal(row.value("upper_prime"), "invalid upper prime");
        const auto gap = row.value("gap").toInteger(-1);
        if (lower < start || lower >= end || lower <= 1 || lower % 2 == 0 || gap <= 0 || gap % 2 != 0 ||
            upper - lower != gap || lowers.contains(text(lower)))
            throw Invalid("a retained pair is impossible");
        lowers.insert(text(lower));
        report.best.append({text(lower), text(upper), quint64(gap)});
    }
    return report;
}
}  // namespace own_reports_detail

// One bounded page under <stateFolder>/tickets. Return next in policy.resume to continue off the UI thread.
inline OwnReportScan readOwnReports(const QString& stateFolder, const QString& genesis, OwnReportPolicy policy = {},
                                    const std::atomic_bool* cancelled = nullptr,
                                    const std::function<void(int read, int total)>& progress = {})
{
    using namespace own_reports_detail;
    OwnReportScan scan;
    if (!policy.showUnpublished) {
        scan.hidden = true;
        return scan;
    }
    const QFileInfo tickets(QDir(stateFolder).filePath(QStringLiteral("tickets")));
    if (!tickets.isDir() || tickets.isSymLink() || tickets.isJunction()) return scan;  // no tickets yet
    static const QRegularExpression ticketName(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    const QString folder = tickets.absoluteFilePath();
    std::unique_ptr<QDirIterator> entries;
    if (policy.resume) {
        auto& cursor = *policy.resume;
        if (cursor.folder != folder || cursor.genesis != genesis || cursor.used.exchange(true) || !cursor.entries) {
            scan.cancelled = true;
            return scan;
        }
        entries = std::move(cursor.entries);
        scan.page = cursor.page;
    } else {
        entries = std::make_unique<QDirIterator>(folder, QDir::AllEntries | QDir::NoDotAndDotDot |
                                                        QDir::Hidden | QDir::System);
    }
    QStringList folders;
    const auto page = takeReportPage(*entries, [&](const QString& path) {
        const QFileInfo dir(path);
        if (!ticketName.match(dir.fileName()).hasMatch() || dir.isSymLink() || dir.isJunction() || !dir.isDir())
            return false;
        if (!QFileInfo::exists(QDir(path).filePath(QStringLiteral("network-report.json"))))
            return false;
        folders.append(dir.fileName());
        return true;
    }, [&] { return cancelled && cancelled->load(); });
    if (page.cancelled) {
        scan.cancelled = true;
        return scan;
    }
    folders.sort();
    for (int i = 0; i < folders.size(); ++i) {
        if (cancelled && cancelled->load()) {
            scan.cancelled = true;
            return scan;
        }
        const auto& ticket = folders[i];
        try {
            const QFileInfo dir(QDir(folder).filePath(ticket));
            if (dir.isSymLink() || dir.isJunction() || !dir.isDir()) throw Invalid("ticket folder changed");
            const QFileInfo file(QDir(dir.filePath()).filePath(QStringLiteral("network-report.json")));
            QFile input(file.filePath());
            if (file.isSymLink() || !file.isFile() || file.size() > MaxReportBytes || !input.open(QIODevice::ReadOnly))
                throw Invalid("unreadable or oversized file");
            const auto raw = input.read(MaxReportBytes + 1);
            if (input.error() != QFileDevice::NoError || raw.size() > MaxReportBytes)
                throw Invalid("unreadable or oversized file");
            QJsonParseError error;
            const auto document = QJsonDocument::fromJson(raw, &error);
            if (error.error != QJsonParseError::NoError || !document.isObject()) throw Invalid("not JSON");
            scan.reports.append(parse(document.object(), ticket, genesis));
        } catch (const std::exception& why) {
            scan.skipped.append(ticket + QStringLiteral(": ") + QString::fromUtf8(why.what()));
        }
        if (progress) progress(i + 1, int(folders.size()));
    }
    if (page.more) {
        scan.next = std::make_shared<OwnReportCursor>();
        scan.next->folder = folder;
        scan.next->genesis = genesis;
        scan.next->page = scan.page + 1;
        scan.next->entries = std::move(entries);
    }
    return scan;
}

// The miner folder whose reports are read. A computer that has not mined the current chain yet may keep the sealed
// reports of an earlier PGN chain beside it: <data>/<genesis>/<miner>. The primes are the same numbers on every
// chain, so these reports stay valid data; earlier says that they are not those of the current chain.
struct MinerFolder {
    QString state, genesis;
    bool earlier = false;
};
inline bool holdsOwnReport(const QString& stateFolder)
{
    const QFileInfo tickets(QDir(stateFolder).filePath(QStringLiteral("tickets")));
    if (!tickets.isDir() || tickets.isSymLink() || tickets.isJunction()) return false;
    QDirIterator entries(tickets.absoluteFilePath(), QDir::Dirs | QDir::NoDotAndDotDot);
    for (std::size_t seen = 0; entries.hasNext() && seen < own_reports_detail::MaxPageFiles; ++seen)
        if (QFileInfo::exists(QDir(entries.next()).filePath(QStringLiteral("network-report.json")))) return true;
    return false;
}
inline MinerFolder minerFolderWithReports(const QString& stateFolder, const QString& genesis)
{
    const MinerFolder current{stateFolder, genesis, false};
    if (holdsOwnReport(stateFolder)) return current;
    const QString miner = QFileInfo(stateFolder).fileName();
    QDir chain(QFileInfo(stateFolder).absolutePath());  // <data>/<genesis>
    if (miner.isEmpty() || chain.dirName() != genesis || !chain.cdUp()) return current;
    static const QRegularExpression name(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    // The most recent one first: QDir::Time sorts by last change of the chain folder.
    for (const auto& other : chain.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time)) {
        if (other.fileName() == genesis || !name.match(other.fileName()).hasMatch() || other.isSymLink() || other.isJunction()) continue;
        const auto state = QDir(other.absoluteFilePath()).filePath(miner);
        if (holdsOwnReport(state)) return {state, other.fileName(), true};
    }
    return current;
}

// The chain's report roots from one PGN_WORK_VIEW_V1 page (Core or gateway).
struct ChainReportRoot {
    QString root;
    int height = -1;
    bool pending = false;  // listed by a gateway, not yet in a block
};
inline QHash<QString, ChainReportRoot> chainReportRoots(const QJsonObject& page)
{
    QHash<QString, ChainReportRoot> roots;
    if (page.value("schema") != "PGN_WORK_VIEW_V1") return roots;
    for (const auto& value : page.value("reports").toArray()) {
        const auto row = value.toObject();
        if (!own_reports_detail::hash(row.value("request_id")) || !own_reports_detail::hash(row.value("report_root"))) continue;
        roots.insert(row.value("request_id").toString(),
                     {row.value("report_root").toString(), row.value("height").toInt(-1), row.value("source") == "gateway_pending"});
    }
    return roots;
}

inline void markOnChain(OwnReport& report, const QHash<QString, ChainReportRoot>& roots)
{
    const auto found = roots.constFind(report.request);
    if (found == roots.cend()) report.onChain = OwnReport::OnChain::Absent;
    else if (found->root != report.reportRoot) report.onChain = OwnReport::OnChain::Differs;
    else if (found->pending) report.onChain = OwnReport::OnChain::Pending;
    else {
        report.onChain = OwnReport::OnChain::Confirmed;
        report.chainHeight = found->height;
    }
}

// Reads the reports on a worker thread, then asks the chain about each one.
// lookup(request, reply) answers with the work-view page of that request
// (Core: readWorkView("tickets", 0, 1, request); gateway: /v1/work-view).
// Only request identifiers leave this machine; report bodies never do.
class OwnReportRead : public std::enable_shared_from_this<OwnReportRead> {
public:
    using Lookup = std::function<void(const QString& request, std::function<void(QJsonObject page, QString error)>)>;
    using Progress = std::function<void(int read, int total)>;
    using Done = std::function<void(OwnReportScan scan, QString error)>;

    static std::shared_ptr<OwnReportRead> start(QString stateFolder, QString genesis, OwnReportPolicy policy, Lookup lookup,
                                                Progress progress, Done done)
    {
        auto read = std::shared_ptr<OwnReportRead>(new OwnReportRead);
        read->m_lookup = std::move(lookup);
        read->m_progress = std::move(progress);
        read->m_done = std::move(done);
        auto* watcher = new QFutureWatcher<OwnReportScan>();
        QObject::connect(watcher, &QFutureWatcherBase::finished, watcher, [watcher, weak = read->weak_from_this()] {
            const auto scan = watcher->result();
            watcher->deleteLater();
            if (const auto self = weak.lock()) self->files(scan);
        });
        watcher->setFuture(QtConcurrent::run([stateFolder, genesis, policy, cancelled = read->m_cancelled] {
            return readOwnReports(stateFolder, genesis, policy, cancelled.get());
        }));
        return read;
    }

    void cancel() { m_cancelled->store(true); }
    bool running() const { return static_cast<bool>(m_done); }

private:
    OwnReportRead() = default;

    void files(OwnReportScan scan)
    {
        m_scan = std::move(scan);
        if (m_scan.cancelled || m_cancelled->load()) return finish(QStringLiteral("cancelled"));
        m_next = 0;
        ask();
    }

    void ask()
    {
        if (m_cancelled->load()) return finish(QStringLiteral("cancelled"));
        if (!m_lookup || m_next >= m_scan.reports.size()) return finish({});
        const auto request = m_scan.reports[m_next].request;
        m_lookup(request, [weak = weak_from_this()](QJsonObject page, QString error) {
            const auto self = weak.lock();
            if (!self || !self->m_done) return;
            auto& report = self->m_scan.reports[self->m_next];
            if (error.isEmpty()) markOnChain(report, chainReportRoots(page));  // unchecked on a failed lookup
            ++self->m_next;
            if (self->m_progress) self->m_progress(int(self->m_next), int(self->m_scan.reports.size()));
            // Through the event loop: a lookup that answers at once must not deepen the stack.
            QTimer::singleShot(0, [weak] {
                if (const auto later = weak.lock()) later->ask();
            });
        });
    }

    void finish(QString error)
    {
        auto done = std::move(m_done);
        m_done = nullptr;
        if (done) done(m_scan, std::move(error));
    }

    std::shared_ptr<std::atomic_bool> m_cancelled = std::make_shared<std::atomic_bool>(false);
    Lookup m_lookup;
    Progress m_progress;
    Done m_done;
    OwnReportScan m_scan;
    qsizetype m_next = 0;
};

// The retained pairs as CSV. Every row carries OwnReportLabel in its first column.
inline QByteArray ownPairsCsv(const QVector<OwnReport>& reports)
{
    const auto chain = [](OwnReport::OnChain state) {
        switch (state) {
        case OwnReport::OnChain::Confirmed: return QStringLiteral("root confirmed on chain");
        case OwnReport::OnChain::Pending: return QStringLiteral("pending");
        case OwnReport::OnChain::Differs: return QStringLiteral("root differs from chain");
        case OwnReport::OnChain::Absent: return QStringLiteral("not on chain");
        case OwnReport::OnChain::Unchecked: break;
        }
        return QStringLiteral("unchecked");
    };
    QByteArray out = "Source,Ticket,Request,Report root,Chain,Lower prime,Upper prime,Gap\r\n";
    for (const auto& report : reports)
        for (const auto& pair : report.best)
            out += QStringLiteral("%1,%2,%3,%4,%5,%6,%7,%8\r\n")
                       .arg(OwnReportLabel, report.ticket, report.request, report.reportRoot, chain(report.onChain),
                            pair.lower, pair.upper, QString::number(pair.gap))
                       .toUtf8();
    return out;
}

}  // namespace pgn::science
