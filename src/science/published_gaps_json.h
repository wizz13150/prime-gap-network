#pragma once

// The gaps themselves, as the Number Lens draws and exports them: the gaps published in the blocks of the chain, and
// the gaps kept in the reports of this computer. Exact decimals travel as text; nothing is rounded or left out.

#include "science/own_reports.h"
#include "science/published_gaps.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>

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

// Spreadsheet export of the published gaps. Primes stay quoted text: a spreadsheet would round them.
inline QByteArray publishedGapsCsv(const PublishedGapSnapshot& snapshot, const QString& origin, const QString& width)
{
    using namespace published_gaps_detail;
    QStringList lines{csvLine({"Lower prime", "Next prime", "Gap", "Merit", "Published as", "Block", "Ticket number", "Request"})};
    for (const auto& gap : snapshot.gaps)
        lines.append(csvLine({gap.lower, gap.upper, QString::number(gap.gap), QString::number(gapMerit(gap), 'f', 4),
                              gap.kind == PublishedGap::Kind::Gold ? QStringLiteral("Gold") : QStringLiteral("Near miss"),
                              QString::number(gap.height), ticketNumber(gap.lower, origin, width), gap.request}));
    return lines.join(QStringLiteral("\r\n")).toUtf8() + "\r\n";
}

inline QJsonObject publishedGapsJson(const PublishedGapSnapshot& snapshot, const QString& origin, const QString& width)
{
    auto out = publishedGapMeta(snapshot);
    out.insert("schema", "PGN_NUMBER_LENS_PUBLISHED_GAPS_V1");
    QJsonArray gaps;
    for (const auto& gap : snapshot.gaps)
        gaps.append(QJsonObject{{"lower", gap.lower}, {"upper", gap.upper}, {"gap", qint64(gap.gap)}, {"merit", gapMerit(gap)},
                                {"published_as", publishedKind(gap.kind)}, {"block", gap.height}, {"block_hash", gap.block},
                                {"ticket", published_gaps_detail::ticketNumber(gap.lower, origin, width)}, {"request", gap.request}});
    out.insert("gaps", gaps);
    return out;
}

inline QByteArray ownGapsCsv(const OwnReportScan& scan, const QString& origin, const QString& width)
{
    using namespace published_gaps_detail;
    QStringList lines{csvLine({"Lower prime", "Next prime", "Gap", "Merit", "Ticket number", "Request"})};
    for (const auto& report : scan.reports)
        for (const auto& kept : report.best) {
            PublishedGap gap;
            gap.lower = kept.lower;
            gap.gap = kept.gap;
            lines.append(csvLine({kept.lower, kept.upper, QString::number(kept.gap), QString::number(gapMerit(gap), 'f', 4),
                                  ticketNumber(kept.lower, origin, width), report.request}));
        }
    return lines.join(QStringLiteral("\r\n")).toUtf8() + "\r\n";
}

}  // namespace pgn::science
