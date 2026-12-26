#pragma once
// Bridge for Map of tickets and Persistence diagram (channel "shapes"): the chain's or your tickets, from the same
// input as Extremes per ticket, or real tickets of an exact sieve on request. Every number is computed here.

#include "science/exact_sieve.h"
#include "science/gap_extremes_json.h"
#include "science/order_nulls_json.h"
#include "science/shapes.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <algorithm>
#include <cmath>

namespace pgn::science {

namespace shapes_detail {
inline QJsonObject verdict(const shapes::Verdict& v)
{
    auto c = comparisonJson(v.c);
    c.insert("adjusted_sigmas", finiteOrNull(v.adjustedSigmas));
    c.insert("adjusted_zone", QString::fromLatin1(v.adjustedZone));
    return c;
}
// Each feature: its dimension, the sizes at which it appears and is gone, then the ranges linked by it, two by two.
inline QJsonArray diagram(const std::vector<shapes::Interval>& d, bool linked)
{
    QJsonArray out;
    for (const auto& v : d) {
        if (!(v.life() > 0)) continue;
        QJsonArray row{v.dim, std::round(v.birth * 1e4) / 1e4, std::round(v.death * 1e4) / 1e4};
        if (linked) {
            QJsonArray links;
            for (const auto& [i, j] : v.links) links.append(int(i)), links.append(int(j));
            row.append(links);
        }
        out.append(row);
    }
    return out;
}
}  // namespace shapes_detail

// `lowers` holds the exact lower prime of each ticket's largest gap: the page reads the number of the range from it, on
// the chain's grid. A sieve has no such grid and names its ranges by their first integer.
inline QJsonObject shapesPacket(const QString& source, const std::vector<extremes::Ticket>& tickets, double lnX, double width,
                                const QJsonObject& counts, const QString& label = {}, int worlds = 199, int shapeWorlds = 99,
                                const std::vector<QString>& lowers = {})
{
    QJsonObject packet{{"channel", "shapes"}, {"source", source}};
    if (!label.isEmpty()) packet.insert("label", label);
    const auto r = shapes::analyse(tickets, lnX, width, worlds, shapeWorlds);
    if (!r.error.isEmpty()) {
        packet.insert("status", "too_few");
        packet.insert("error", r.error);
        packet.insert("tickets", int(tickets.size()));
        return packet;
    }
    const auto round = [](double v, double unit) { return std::round(v / unit) * unit; };
    const auto named = [&](QJsonObject point, std::size_t ticket) {
        if (ticket < lowers.size()) point.insert("lower", lowers[ticket]);
        else point.insert("start", tickets[ticket].order);
        return point;
    };
    QJsonArray points;
    for (std::size_t m = 0; m < r.map.size(); ++m) {
        const bool real = m < r.mapped.size();
        QJsonArray gaps;
        const auto& row = real ? r.real.rows[r.mapped[m]] : r.world[m - r.mapped.size()];
        for (const double v : row) gaps.append(std::round(v * lnX));
        QJsonObject p{{"x", round(r.map[m][0], 0.001)}, {"y", round(r.map[m][1], 0.001)}, {"kind", real ? "real" : "cramer"}, {"gaps", gaps}};
        if (real) {
            p = named(p, r.real.tickets[r.mapped[m]]);
            p.insert("isolation", round(r.realDensity.scores[m], 0.001));
        }
        points.append(p);
    }
    QJsonArray shaped;
    for (std::size_t m = 0; m < r.shaped.size(); ++m) {
        QJsonArray gaps;
        for (const double v : r.real.rows[r.shaped[m]]) gaps.append(std::round(v * lnX));
        shaped.append(named({{"gaps", gaps}, {"x", round(r.shapedMap[m][0], 0.001)}, {"y", round(r.shapedMap[m][1], 0.001)}}, r.real.tickets[r.shaped[m]]));
    }
    QJsonArray ranks;
    for (const int k : r.real.ranks) ranks.append(k);
    std::vector<double> deaths;
    for (const auto& v : r.diagram)
        if (v.dim == 0) deaths.push_back(v.death);
    packet.insert("status", "ready");
    packet.insert("schema", "PGN_NUMBER_LENS_SHAPES_V1");
    packet.insert("ranks", ranks);
    packet.insert("tickets", int(r.real.rows.size()));
    packet.insert("dropped", r.real.dropped);
    packet.insert("mapped", int(r.mapped.size()));
    packet.insert("shaped", int(r.shaped.size()));
    packet.insert("points", points);
    packet.insert("shape_points", shaped);
    packet.insert("isolated_above", finiteOrNull(r.isolatedAbove));
    packet.insert("diagram", shapes_detail::diagram(r.diagram, true));
    packet.insert("world_diagram", shapes_detail::diagram(r.worldDiagram, false));
    packet.insert("typical", finiteOrNull(shapes::median(deaths)));
    packet.insert("stats", QJsonObject{{"clumpiness", shapes_detail::verdict(r.clumpiness)}, {"isolation", shapes_detail::verdict(r.isolation)},
                                       {"groups", shapes_detail::verdict(r.groups)}, {"loops", shapes_detail::verdict(r.loops)}});
    packet.insert("worlds", worlds);
    packet.insert("shape_worlds", shapeWorlds);
    packet.insert("ln_x", lnX);
    packet.insert("width", width);
    packet.insert("counts", counts);
    packet.insert("model", "Cramér tickets of the same width and height (largest gaps by Rényi's representation, even lengths)");
    return packet;
}

inline QJsonObject shapesFor(const QString& source, const ExtremeInput& input)
{
    if (!input.error.isEmpty() || input.tickets.empty())
        return {{"channel", "shapes"}, {"source", source}, {"status", "unavailable"},
                {"error", input.error.isEmpty() ? QStringLiteral("No ranges to read.") : input.error}};
    return shapesPacket(source, input.tickets, input.lnX, input.width, input.counts, {}, 199, 99, input.topLowers);
}

// Real tickets for everyone: 200 blocks of 200 000 integers from 10^9, each with its 100 largest gaps.
inline constexpr std::uint64_t ShapesSieveStart = 1000000000, ShapesSieveWidth = 200000;
inline constexpr int ShapesSieveTickets = 200;
inline std::vector<extremes::Ticket> shapesSieveTickets()
{
    auto out = std::vector<extremes::Ticket>(std::size_t(ShapesSieveTickets));
    for (int t = 0; t < ShapesSieveTickets; ++t) out[std::size_t(t)].order = double(ShapesSieveStart + std::uint64_t(t) * ShapesSieveWidth);
    const std::uint64_t end = ShapesSieveStart + std::uint64_t(ShapesSieveTickets) * ShapesSieveWidth;
    std::uint64_t previous = 0;
    sieve::forEachPrime(ShapesSieveStart, end + 2000, [&](std::uint64_t p) {
        if (previous) {
            auto& gaps = out[std::size_t((previous - ShapesSieveStart) / ShapesSieveWidth)].gaps;
            gaps.push_back(double(p - previous));
        }
        previous = p;
        return p < end;
    });
    for (auto& t : out) {
        std::sort(t.gaps.begin(), t.gaps.end(), std::greater<double>());
        if (t.gaps.size() > 100) t.gaps.resize(100);
    }
    return out;
}
inline QJsonObject shapesSievePacket(int worlds = 199, int shapeWorlds = 99)
{
    const double lnX = std::log(double(ShapesSieveStart) + double(ShapesSieveTickets) * double(ShapesSieveWidth) / 2);
    return shapesPacket("sieve", shapesSieveTickets(), lnX, double(ShapesSieveWidth),
                        QJsonObject{{"start", double(ShapesSieveStart)}, {"width", double(ShapesSieveWidth)}, {"tickets", ShapesSieveTickets}},
                        QStringLiteral("Exact sieve: 200 ranges of 200,000 integers from 1,000,000,000, the 100 largest gaps of each"), worlds, shapeWorlds);
}

}  // namespace pgn::science
