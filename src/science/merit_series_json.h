#pragma once
// Bridge for "Merit over your tickets" (channel "merits"): computed from the same tickets as Extremes per ticket
// (the chain's published gaps, in the order of their blocks, or this computer's own reports, along the number
// line), off the interface thread.

#include "science/gap_extremes_json.h"
#include "science/merit_series.h"
#include "science/order_nulls_json.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace pgn::science {

inline QJsonObject meritsFor(const QString& source, const ExtremeInput& input, int worlds = 199,
                             std::uint64_t seed = merits::DefaultSeed)
{
    QJsonObject packet{{"channel", "merits"}, {"source", source}, {"counts", input.counts}, {"order_label", input.orderLabel}};
    if (source == "own") packet.insert("label", OwnReportLabel);
    if (!input.error.isEmpty()) {
        packet.insert("status", "unavailable");
        packet.insert("error", input.error.left(300));
        return packet;
    }
    std::vector<std::pair<double, double>> tickets;
    for (std::size_t i = 0; i < input.tickets.size() && i < input.topMerits.size(); ++i)
        tickets.emplace_back(input.tickets[i].order, input.topMerits[i]);
    const auto r = merits::analyse(tickets, worlds, seed);
    packet.insert("schema", "PGN_NUMBER_LENS_MERITS_V1");
    packet.insert("tickets", int(r.merit.size()));
    QJsonArray points;
    for (std::size_t i = 0; i < r.merit.size(); ++i) points.append(QJsonArray{finiteOrNull(r.order[i]), finiteOrNull(r.merit[i])});
    packet.insert("points", points);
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
    return packet;
}

}  // namespace pgn::science
