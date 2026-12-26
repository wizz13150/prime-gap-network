#pragma once

// The gaps themselves, as the Number Lens draws and exports them: the gaps published in the blocks of the chain, and
// the gaps kept in the reports of this computer. Exact decimals travel as text; nothing is rounded or left out.

#include "science/own_reports.h"
#include "science/published_gaps.h"

#include <QHash>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QSet>

namespace pgn::science {

inline QString publishedKind(PublishedGap::Kind kind)
{
    return kind == PublishedGap::Kind::Gold ? QStringLiteral("gold") : QStringLiteral("near");
}

// Pages for the WebView bridge, each under maxBytes of rows: [block, kind, request, lower prime, gap].
inline QList<QJsonObject> gapPackets(const QString& source, const QJsonObject& meta, const QJsonArray& rows, int generation,
                                     int maxBytes = 200 * 1024)
{
    QList<QJsonArray> chunks{QJsonArray{}};
    qsizetype used = 0;
    for (const auto& row : rows) {
        const auto size = QJsonDocument(row.toArray()).toJson(QJsonDocument::Compact).size() + 1;
        if (!chunks.last().isEmpty() && used + size > maxBytes) {
            chunks.append(QJsonArray{});
            used = 0;
        }
        chunks.last().append(row);
        used += size;
    }
    QList<QJsonObject> packets;
    for (qsizetype i = 0; i < chunks.size(); ++i)
        packets.append({{"channel", "published"}, {"source", source}, {"status", "ready"}, {"generation", generation},
                        {"page", int(i)}, {"pages", int(chunks.size())}, {"meta", meta}, {"rows", chunks[i]}});
    return packets;
}

inline QJsonObject publishedGapMeta(const PublishedGapSnapshot& snapshot)
{
    QJsonArray unreadable;
    for (const int height : snapshot.unreadableHeights) unreadable.append(height);
    QJsonArray targets;  // Gold merit target of each block, × 65536, from height 1 (-1: unknown)
    for (const int target : snapshot.targetsQ16) targets.append(target);
    return {{"genesis", snapshot.genesis}, {"tip", snapshot.tip}, {"height", snapshot.height}, {"gold_blocks", snapshot.goldBlocks},
            {"without_science", snapshot.blocksWithoutScience}, {"unreadable", unreadable}, {"targets_q16", targets}};
}

inline QList<QJsonObject> publishedGapPackets(const PublishedGapSnapshot& snapshot, int generation, int maxBytes = 200 * 1024)
{
    QJsonArray rows;
    for (const auto& gap : snapshot.gaps)
        rows.append(QJsonArray{gap.height, publishedKind(gap.kind), gap.request, gap.lower, qint64(gap.gap)});
    return gapPackets(QStringLiteral("chain"), publishedGapMeta(snapshot), rows, generation, maxBytes);
}

// What each report declares against what its list keeps: [request, start, positions, declared gaps, kept gaps]. The
// declared total is the sum of the 100 counts of the report; only the miner's own copy holds it, the chain does not.
inline QJsonObject ownListPacket(const OwnReportScan& scan, const QString& genesis)
{
    QJsonArray rows;
    for (const auto& report : scan.reports)
        rows.append(QJsonArray{report.request, report.start, report.positions, report.countTotal, int(report.best.size())});
    return {{"channel", "declared"}, {"status", "ready"}, {"genesis", genesis},
            {"skipped", int(scan.skipped.size())}, {"more", bool(scan.next)}, {"rows", rows}};
}

// One page of this computer's reports. A report whose registration block is unknown carries block -1.
inline QList<QJsonObject> ownGapPackets(const OwnReportScan& scan, int generation, int maxBytes = 200 * 1024)
{
    QJsonArray rows;
    for (const auto& report : scan.reports)
        for (const auto& gap : report.best)
            rows.append(QJsonArray{report.chainHeight, QStringLiteral("own"), report.request, gap.lower, qint64(gap.gap)});
    return gapPackets(QStringLiteral("own"),
                      {{"reports", int(scan.reports.size())}, {"skipped", int(scan.skipped.size())}, {"page", qint64(scan.page)},
                       {"more", bool(scan.next)}},
                      rows, generation, maxBytes);
}

namespace published_gaps_detail {
// Ticket number of a prime on the grid of the chain, counted from 1; empty when the grid is unknown.
inline QString ticketNumber(const QString& lower, const QString& origin, const QString& width)
{
    static const QRegularExpression decimal(QStringLiteral("\\A(?:0|[1-9][0-9]{0,159})\\z"));
    if (!decimal.match(origin).hasMatch() || !decimal.match(width).hasMatch() || width == QStringLiteral("0")) return {};
    using boost::multiprecision::cpp_int;
    const cpp_int p(lower.toStdString()), o(origin.toStdString());
    if (p < o) return {};
    const cpp_int number = (p - o) / cpp_int(width.toStdString()) + 1;
    return QString::fromStdString(number.str());
}

inline QString csvLine(const QStringList& cells)
{
    QStringList quoted;
    for (auto cell : cells) quoted.append(QStringLiteral("\"") + cell.replace('"', QStringLiteral("\"\"")) + '"');
    return quoted.join(',');
}
}  // namespace published_gaps_detail

// The files are written one gap at a time: none waits in memory and there is no maximum. step hears of every gap
// and stops the file by answering false.
// Spreadsheet export of the published gaps. Primes stay quoted text: a spreadsheet would round them.
inline void writePublishedGapsCsv(const PublishedGapSnapshot& snapshot, const QString& origin, const QString& width, QIODevice& out,
                                  const std::function<bool(qsizetype done, qsizetype total)>& step = {})
{
    using namespace published_gaps_detail;
    const auto line = [&out](const QStringList& cells) { out.write((csvLine(cells) + QStringLiteral("\r\n")).toUtf8()); };
    line({"Lower prime", "Next prime", "Gap", "Merit", "Published as", "Block", "Ticket number", "Request"});
    for (qsizetype i = 0; i < snapshot.gaps.size(); ++i) {
        if (step && !step(i, snapshot.gaps.size())) return;
        const auto& gap = snapshot.gaps[i];
        line({gap.lower, gap.upper, QString::number(gap.gap), QString::number(gapMerit(gap), 'f', 4),
              gap.kind == PublishedGap::Kind::Gold ? QStringLiteral("Gold") : QStringLiteral("Near miss"),
              QString::number(gap.height), ticketNumber(gap.lower, origin, width), gap.request});
    }
}

// What one person published, whichever computer mined it: the gaps of their ranges. A block also publishes near misses of
// others, so its miner says nothing of them; only its Gold is theirs, even before the ledger knows the range it came from.
inline PublishedGapSnapshot publishedBy(PublishedGapSnapshot snapshot, const QString& origin, const QString& width,
                                        const QSet<QString>& tickets, const QSet<int>& golds)
{
    snapshot.gaps.removeIf([&](const PublishedGap& gap) {
        return !(gap.kind == PublishedGap::Kind::Gold && golds.contains(gap.height)) &&
               !tickets.contains(published_gaps_detail::ticketNumber(gap.lower, origin, width));
    });
    return snapshot;
}

// The JSON file: this object, with one publishedGapJson per gap in its "gaps".
inline QJsonObject publishedGapsHead(const PublishedGapSnapshot& snapshot)
{
    auto out = publishedGapMeta(snapshot);
    out.insert("schema", "PGN_NUMBER_LENS_PUBLISHED_GAPS_V1");
    return out;
}
inline QJsonObject publishedGapJson(const PublishedGap& gap, const QString& origin, const QString& width)
{
    return {{"lower", gap.lower}, {"upper", gap.upper}, {"gap", qint64(gap.gap)}, {"merit", gapMerit(gap)},
            {"published_as", publishedKind(gap.kind)}, {"block", gap.height}, {"block_hash", gap.block},
            {"ticket", published_gaps_detail::ticketNumber(gap.lower, origin, width)}, {"request", gap.request}};
}

// The gaps a list of the page holds, in its order: rows of [block, request, lower prime, gap, 1 for Gold]. The values written are
// those read from the chain, never those of the page. False when one of them is no longer on the chain.
inline bool keepListedGaps(PublishedGapSnapshot& snapshot, const QJsonArray& rows)
{
    const auto name = [](int height, const QString& request, const QString& lower, qint64 gap, bool gold) {
        return QStringLiteral("%1 %2 %3 %4 %5").arg(height).arg(request, lower).arg(gap).arg(gold);
    };
    QHash<QString, qsizetype> places;
    places.reserve(snapshot.gaps.size());
    for (qsizetype i = 0; i < snapshot.gaps.size(); ++i) {
        const auto& gap = snapshot.gaps.at(i);
        places.insert(name(gap.height, gap.request, gap.lower, gap.gap, gap.kind == PublishedGap::Kind::Gold), i);
    }
    decltype(snapshot.gaps) kept;
    kept.reserve(rows.size());
    for (const auto& value : rows) {
        const auto row = value.toArray();
        const auto at = places.constFind(name(row.at(0).toInt(), row.at(1).toString(), row.at(2).toString(), row.at(3).toInteger(), row.at(4).toInt() == 1));
        if (at == places.cend()) return false;
        kept.append(snapshot.gaps.at(*at));
    }
    snapshot.gaps = std::move(kept);
    return true;
}

// The page of this computer's reports on screen, to find a list of it again the same way. Block -1: not on the chain yet;
// the height is the last block of its reports.
inline PublishedGapSnapshot ownGapSnapshot(const OwnReportScan& scan)
{
    PublishedGapSnapshot out;
    out.height = -1;
    for (const auto& report : scan.reports)
        for (const auto& kept : report.best) {
            out.height = std::max(out.height, report.chainHeight);
            PublishedGap gap;
            gap.kind = PublishedGap::Kind::NearMiss;
            gap.height = report.chainHeight;
            gap.request = report.request;
            gap.lower = kept.lower;
            gap.upper = kept.upper;
            gap.gap = kept.gap;
            out.gaps.append(std::move(gap));
        }
    return out;
}

// The Workbench selection (Alex, 21 Dec 2026), from the gaps Horizon holds: the page only says which ones.
inline void writeSelectionCsv(const QVector<PublishedGap>& gaps, QIODevice& out,
                              const std::function<bool(qsizetype done, qsizetype total)>& step = {})
{
    out.write("block,report,lower_prime,upper_prime,gap,merit\n");
    for (qsizetype i = 0; i < gaps.size(); ++i) {
        if (step && !step(i, gaps.size())) return;
        const auto& gap = gaps.at(i);
        out.write(QStringLiteral("%1,%2,%3,%4,%5,%6\n").arg(gap.height < 0 ? QString() : QString::number(gap.height), gap.request, gap.lower, gap.upper,
                                                            QString::number(gap.gap), QString::number(gapMerit(gap), 'f', 6)).toUtf8());
    }
}
inline QJsonObject selectedGapJson(const PublishedGap& gap)
{
    return {{"block", gap.height < 0 ? QJsonValue() : QJsonValue(gap.height)}, {"report", gap.request}, {"lower_prime", gap.lower},
            {"upper_prime", gap.upper}, {"gap", qint64(gap.gap)}, {"merit", gapMerit(gap)}};
}

// A list of this computer's gaps, with the columns of the file of all of them.
inline void writeListedOwnGapsCsv(const QVector<PublishedGap>& gaps, const QString& origin, const QString& width, QIODevice& out,
                                  const std::function<bool(qsizetype done, qsizetype total)>& step = {})
{
    using namespace published_gaps_detail;
    const auto line = [&out](const QStringList& cells) { out.write((csvLine(cells) + QStringLiteral("\r\n")).toUtf8()); };
    line({"Lower prime", "Next prime", "Gap", "Merit", "Ticket number", "Request"});
    for (qsizetype i = 0; i < gaps.size(); ++i) {
        if (step && !step(i, gaps.size())) return;
        const auto& gap = gaps.at(i);
        line({gap.lower, gap.upper, QString::number(gap.gap), QString::number(gapMerit(gap), 'f', 4), ticketNumber(gap.lower, origin, width), gap.request});
    }
}

// Every report of this computer, page after page; the screen shows one page. Returns why the file is not whole, or nothing.
// skipped: damaged report files, whose gaps nobody can read.
inline QString writeOwnGapsCsv(const QString& stateFolder, const QString& genesis, const QString& origin, const QString& width,
                               QIODevice& out, const std::atomic_bool* stop = nullptr, qsizetype* skipped = nullptr,
                               const std::function<bool(qsizetype done, qsizetype total)>& step = {})
{
    using namespace published_gaps_detail;
    const auto line = [&out](const QStringList& cells) { out.write((csvLine(cells) + QStringLiteral("\r\n")).toUtf8()); };
    line({"Lower prime", "Next prime", "Gap", "Merit", "Ticket number", "Request"});
    qsizetype done = 0;
    for (OwnReportPolicy page;;) {
        const auto scan = readOwnReports(stateFolder, genesis, page, stop);
        if (scan.cancelled) return QStringLiteral("the reports were not all read");
        if (skipped) *skipped += scan.skipped.size();
        for (const auto& report : scan.reports) {
            for (const auto& kept : report.best) {
                if (step && !step(++done, 0)) return QStringLiteral("the reports were not all read");
                PublishedGap gap;
                gap.lower = kept.lower;
                gap.gap = kept.gap;
                line({kept.lower, kept.upper, QString::number(kept.gap), QString::number(gapMerit(gap), 'f', 4),
                      ticketNumber(kept.lower, origin, width), report.request});
            }
        }
        if (!scan.next) return {};
        page.resume = scan.next;
    }
}

}  // namespace pgn::science
