#pragma once

// The chain one quint at a time (Robert, 31 Dec 2026). A quint is 1e18 numbers, short for quintillion: 4,000 tickets of
// 2.5e14. Quints are gathered by the hundred, 1e20; a longer unit would never be complete.
#include "science/gap_extremes_json.h"
#include "science/published_gaps.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>

#include <boost/multiprecision/cpp_int.hpp>

#include <map>
#include <optional>

namespace pgn::science::quints {
using boost::multiprecision::cpp_int;

inline const cpp_int& quint() { static const cpp_int size = boost::multiprecision::pow(cpp_int(10), 18); return size; }
inline const cpp_int& hundred() { static const cpp_int size = quint() * 100; return size; }

struct Part {
    cpp_int from, to;
    bool holds(const cpp_int& at) const { return at >= from && at < to; }
};
// 150000000000000000000 -> "1.50e20": every quint of the search keeps the same number of figures.
inline QString nameOf(const cpp_int& from, bool many = false)
{
    const auto digits = QString::fromStdString(from.str());
    const auto kept = digits.size() - (many ? 20 : 18);
    if (kept < 1) return digits;
    return digits.left(1) + (kept > 1 ? QLatin1Char('.') + digits.mid(1, kept - 1) : QString()) + QLatin1Char('e') + QString::number(digits.size() - 1);
}
// "quint:150000000000000000000" or "hundred:100000000000000000000", as the page names its choice; nothing for the whole chain.
inline std::optional<Part> partOf(const QString& choice)
{
    const bool many = choice.startsWith(QStringLiteral("hundred:"));
    if (!many && !choice.startsWith(QStringLiteral("quint:"))) return {};
    const auto text = choice.mid(choice.indexOf(QLatin1Char(':')) + 1);
    if (!extremes_detail::decimal(text)) return {};
    const auto& size = many ? hundred() : quint();
    const cpp_int from(text.toStdString());
    if (from % size != 0) return {};
    return Part{from, from + size};
}

// What the name of a file says of the part it holds: "-quint-1.50e20", or nothing.
inline QString fileMark(const QString& choice)
{
    const auto part = partOf(choice);
    if (!part) return {};
    const bool many = part->to - part->from == hundred();
    return (many ? QStringLiteral("-from-") : QStringLiteral("-quint-")) + nameOf(part->from, many);
}

// What the page may choose, in the order of the numbers: how many tickets of each one are on the chain, out of how many.
inline QJsonArray listOf(const QJsonObject& reports)
{
    const auto origin = reports.value("range_origin").toString(), width = reports.value("ticket_width").toString();
    if (!extremes_detail::decimal(origin) || !extremes_detail::decimal(width) || cpp_int(width.toStdString()) <= 0) return {};
    const cpp_int base(origin.toStdString()), unit(width.toStdString());
    std::map<cpp_int, QSet<QString>> held, many;
    for (const auto& value : reports.value("rows").toArray()) {
        const auto start = value.toObject().value("start").toString();
        if (!extremes_detail::decimal(start)) continue;
        const cpp_int at(start.toStdString());
        if (at < base) continue;
        held[at / quint()].insert(start);
        many[at / hundred()].insert(start);
    }
    QJsonArray out;
    const auto add = [&](const std::map<cpp_int, QSet<QString>>& parts, const cpp_int& size, const char* kind) {
        for (const auto& [index, starts] : parts) {
            const cpp_int from = index * size, to = from + size, first = std::max(from, base);
            const cpp_int all = (to - first + unit - 1) / unit;
            out.append(QJsonObject{{"id", QLatin1String(kind) + QLatin1Char(':') + QString::fromStdString(from.str())},
                                   {"name", nameOf(from, size != quint())}, {"many", size != quint()},
                                   {"tickets", qint64(starts.size())}, {"total", all.convert_to<qint64>()}});
        }
    };
    add(held, quint(), "quint");
    if (many.size() > 1) add(many, hundred(), "hundred");  // one alone is the whole chain
    return out;
}

inline QJsonObject only(QJsonObject reports, const std::optional<Part>& part)
{
    if (!part) return reports;
    QJsonArray rows;
    for (const auto& value : reports.value("rows").toArray()) {
        const auto start = value.toObject().value("start").toString();
        if (extremes_detail::decimal(start) && part->holds(cpp_int(start.toStdString()))) rows.append(value);
    }
    reports.insert("disclosed", qint64(rows.size()));
    reports.insert("rows", rows);
    return reports;
}

// A ticket whose report two blocks paid (ticket of blocks 635 and 636) is one ticket: a complete quint has 4,000 of them, never
// 4,001. The first payment is the one kept. The files saved from the page keep every report.
inline QJsonObject once(QJsonObject reports)
{
    QSet<QString> seen;
    QJsonArray rows;
    const auto all = reports.value("rows").toArray();
    for (const auto& value : all) {
        const auto start = value.toObject().value("start").toString();
        if (!start.isEmpty() && seen.contains(start)) continue;
        seen.insert(start);
        rows.append(value);
    }
    if (rows.size() == all.size()) return reports;
    if (reports.contains("disclosed")) reports.insert("disclosed", reports.value("disclosed").toInteger() - (all.size() - rows.size()));
    reports.insert("rows", rows);
    return reports;
}

inline PublishedGapSnapshot only(PublishedGapSnapshot chain, const std::optional<Part>& part)
{
    if (!part) return chain;
    QVector<PublishedGap> gaps;
    QSet<int> golds;
    for (const auto& gap : chain.gaps) {
        if (!extremes_detail::decimal(gap.lower) || !part->holds(cpp_int(gap.lower.toStdString()))) continue;
        if (gap.kind == PublishedGap::Kind::Gold) golds.insert(gap.height);
        gaps.append(gap);
    }
    chain.goldBlocks = int(golds.size());
    chain.gaps = std::move(gaps);
    return chain;
}
}  // namespace pgn::science::quints
