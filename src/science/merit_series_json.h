#pragma once
// Bridge for "Merit over your tickets" (channel "merits"): computed from the same tickets as Extremes per ticket
// (the chain's published gaps, or this computer's own reports), along the number line, off the interface thread.
// Never in the order of the blocks: the first 668 published only the tickets with a Gold and the others came later,
// so that order starts with a step the numbers do not have.

#include "science/gap_extremes_json.h"
#include "science/merit_series.h"
#include "science/order_nulls_json.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <algorithm>
#include <cmath>
#include <tuple>
#include <vector>

namespace pgn::science {

inline constexpr std::size_t MeritCurvePoints = 600;

inline QJsonObject meritsFor(const QString& source, const ExtremeInput& input, int worlds = 199,
                             std::uint64_t seed = merits::DefaultSeed)
{
    QJsonObject packet{{"channel", "merits"}, {"source", source}, {"counts", input.counts}, {"order_label", input.places.empty() ? input.orderLabel : QStringLiteral("Ticket on the number line")}};
    if (source == "own") packet.insert("label", OwnReportLabel);
    if (!input.error.isEmpty()) {
        packet.insert("status", "unavailable");
        packet.insert("error", input.error.left(300));
        return packet;
    }
    const auto place = [&](std::size_t i) { return i < input.places.size() ? input.places[i] : input.tickets[i].order; };
    std::vector<std::pair<double, double>> tickets;
    for (std::size_t i = 0; i < input.tickets.size() && i < input.topMerits.size(); ++i)
        tickets.emplace_back(place(i), input.topMerits[i]);
    const auto r = merits::analyse(tickets, worlds, seed);
    packet.insert("schema", "PGN_NUMBER_LENS_MERITS_V1");
    packet.insert("tickets", int(r.merit.size()));
    QJsonArray points;
    for (std::size_t i = 0; i < r.merit.size(); ++i) points.append(QJsonArray{finiteOrNull(r.order[i]), finiteOrNull(r.merit[i])});
    packet.insert("points", points);
    // The exact lower prime of each point, in the same order as `points` (the same filter and sort as merits::analyse),
    // so the page can light a pinned gap here (Number Lens pin, mockup of 9 Dec 2026). With it, the exact length of
    // that gap (the ticket's largest, an integer), for Gap section on the current chain (task NL, 11 Dec 2026).
    {
        std::vector<std::tuple<double, double, QString, double>> rows;
        for (std::size_t i = 0; i < input.tickets.size() && i < input.topMerits.size(); ++i)
            rows.emplace_back(place(i), input.topMerits[i], i < input.topLowers.size() ? input.topLowers[i] : QString(),
                              input.tickets[i].gaps.empty() ? extremes::NaN : input.tickets[i].gaps.front());
        rows.erase(std::remove_if(rows.begin(), rows.end(), [](const auto& t) {
                       return !std::isfinite(std::get<0>(t)) || !std::isfinite(std::get<1>(t)) || std::get<1>(t) <= 0; }),
                   rows.end());
        if (int(rows.size()) >= merits::MinTickets)
            std::stable_sort(rows.begin(), rows.end(), [](const auto& x, const auto& y) { return std::get<0>(x) < std::get<0>(y); });
        if (rows.size() == r.merit.size()) {
            QJsonArray lowers, gaps;
            for (const auto& row : rows) {
                lowers.append(std::get<2>(row));
                const double g = std::get<3>(row);
                gaps.append(std::isfinite(g) && g > 0 && g < 9007199254740992.0 && g == std::floor(g) ? QJsonValue(qint64(g)) : QJsonValue());
            }
            packet.insert("lowers", lowers);
            packet.insert("gaps", gaps);
        }
    }
    if (!r.error.isEmpty()) {
        packet.insert("status", r.merit.empty() ? "empty" : "too_few");
        packet.insert("error", r.error);
        packet.insert("min_tickets", merits::MinTickets);
        return packet;
    }
    const auto array = [](const std::vector<double>& v) {
        QJsonArray out;
        for (const double x : v) out.append(finiteOrNull(x));
        return out;
    };
    QJsonObject stats;
    for (const auto& s : r.stats) {
        auto c = comparisonJson(s.c);
        double a = s.adjustedSigmas;
        if (s.c.sigmas < 0 && std::isfinite(a)) a = -a;
        c.insert("adjusted_sigmas", finiteOrNull(a));
        c.insert("adjusted_zone", QString::fromLatin1(s.adjustedZone));
        stats.insert(QString::fromLatin1(s.key), c);
    }
    packet.insert("status", "ready");
    packet.insert("window", int(r.window));
    packet.insert("median", finiteOrNull(r.median));
    packet.insert("mean", array(r.mean));
    packet.insert("low", array(r.low));
    packet.insert("high", array(r.high));
    packet.insert("stats", stats);
    packet.insert("worlds", worlds);
    packet.insert("seed", QString::number(seed));
    packet.insert("model", "The same merits in a shuffled order");
    const auto levels = merits::doublings(r.merit, worlds, seed);
    QJsonArray doublings;
    for (const auto& d : levels) {
        QJsonArray curve;  // ranges read so far, rolling mean, band
        for (const auto i : extremes_detail::thin(d.mean.size(), MeritCurvePoints))
            curve.append(QJsonArray{double((i + d.window) * d.tickets), finiteOrNull(d.mean[i]), finiteOrNull(d.low[i]), finiteOrNull(d.high[i])});
        doublings.append(QJsonObject{{"tickets", int(d.tickets)}, {"values", int(d.best.size())}, {"window", int(d.window)},
                                     {"average", finiteOrNull(d.average)}, {"curve", curve}});
    }
    packet.insert("doublings", doublings);
    if (levels.size() > 1)
        packet.insert("doubling_step", finiteOrNull((levels.back().average - levels.front().average) / double(levels.size() - 1)));
    return packet;
}

}  // namespace pgn::science
