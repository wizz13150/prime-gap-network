#pragma once
// Bridge for Spacing of large gaps (channel "spacing"): the tickets of Extremes per ticket (published gaps or your
// reports), and on request an exact-sieve source that everyone can see.

#include "science/exact_sieve.h"
#include "science/gap_extremes_json.h"
#include "science/gap_spacing.h"
#include "science/order_nulls_json.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace pgn::science {

inline QJsonObject spacingPacket(const QString& source, const std::vector<std::vector<double>>& placements, const QJsonObject& counts,
                                 int worlds = 199)
{
    QJsonObject packet{{"channel", "spacing"}, {"source", source}, {"counts", counts}};
    if (source == "own") packet.insert("label", OwnReportLabel);
    const auto r = spacing::analyse(placements, worlds);
    packet.insert("tickets", r.tickets);
    packet.insert("offered", r.offered);
    packet.insert("spacings", r.spacings);
    if (!r.error.isEmpty()) {
        packet.insert("status", r.tickets == 0 ? "empty" : "too_few");
        packet.insert("error", r.error);
        return packet;
    }
    const auto array = [](const std::vector<double>& v) {
        QJsonArray out;
        for (const double x : v) out.append(finiteOrNull(x));
        return out;
    };
    const auto verdict = [](const spacing::Verdict& v) {
        auto c = comparisonJson(v.c);
        double a = v.adjustedSigmas;
        if (v.c.sigmas < 0 && std::isfinite(a)) a = -a;
        c.insert("adjusted_sigmas", finiteOrNull(a));
        c.insert("adjusted_zone", QString::fromLatin1(v.adjustedZone));
        return c;
    };
    QJsonArray edges;
    for (int i = 0; i <= spacing::Bins; ++i) edges.append(spacing::binEdge(i));
    packet.insert("status", "ready");
    packet.insert("schema", "PGN_NUMBER_LENS_SPACING_V1");
    packet.insert("mean_per_ticket", finiteOrNull(r.meanPerTicket));
    packet.insert("edges", edges);
    packet.insert("histogram", array(r.observed.histogram));
    packet.insert("expected", array(r.expected));
    packet.insert("low", array(r.low));
    packet.insert("high", array(r.high));
    packet.insert("cv", finiteOrNull(r.observed.cv));
    packet.insert("short_share", finiteOrNull(r.observed.shortShare));
    packet.insert("poisson_cv", finiteOrNull(r.poissonCv));
    packet.insert("poisson_short", finiteOrNull(r.poissonShort));
    packet.insert("short", spacing::Short);
    packet.insert("stats", QJsonObject{{"cv", verdict(r.cv)}, {"short", verdict(r.shortShare)}});
    packet.insert("worlds", worlds);
    packet.insert("model", "Poisson: the same number of positions drawn uniformly in each ticket");
    return packet;
}

inline QJsonObject spacingFor(const QString& source, const ExtremeInput& input, int worlds = 199)
{
    if (!input.error.isEmpty()) {
        QJsonObject packet{{"channel", "spacing"}, {"source", source}, {"status", "unavailable"}, {"error", input.error.left(300)}};
        if (source == "own") packet.insert("label", OwnReportLabel);
        return packet;
    }
    return spacingPacket(source, input.placements, input.counts, worlds);
}

// The exact sieve: 100 tickets of 100 000 integers from 10^9, the gaps of 100 or more in each (about 30 a ticket).
inline constexpr std::uint64_t SpacingSieveStart = 1000000000ull, SpacingSieveWidth = 100000;
inline constexpr int SpacingSieveTickets = 100, SpacingSieveMinGap = 100;
inline std::vector<std::vector<double>> spacingSieveTickets(std::uint64_t start = SpacingSieveStart, int tickets = SpacingSieveTickets,
                                                            std::uint64_t width = SpacingSieveWidth, int minGap = SpacingSieveMinGap)
{
    auto out = std::vector<std::vector<double>>(std::size_t(tickets));
    std::uint64_t previous = 0;
    const std::uint64_t end = start + std::uint64_t(tickets) * width;
    sieve::forEachPrime(start, end + 5000, [&](std::uint64_t p) {
        if (previous && p - previous >= std::uint64_t(minGap)) {
            const std::uint64_t t = (previous - start) / width;
            out[std::size_t(t)].push_back(double(previous - start - t * width) / double(width));
        }
        previous = p;
        return p < end;
    });
    return out;
}
inline QJsonObject spacingSievePacket(int worlds = 199)
{
    auto packet = spacingPacket("sieve", spacingSieveTickets(),
                                QJsonObject{{"tickets", SpacingSieveTickets}, {"ticket_width", QString::number(SpacingSieveWidth)},
                                            {"start", QString::number(SpacingSieveStart)}, {"min_gap", SpacingSieveMinGap}}, worlds);
    packet.insert("label", QStringLiteral("Exact sieve: %1 tickets of 100,000 integers from 1,000,000,000; gaps of %2 or more")
                               .arg(SpacingSieveTickets).arg(SpacingSieveMinGap));
    return packet;
}

}  // namespace pgn::science
