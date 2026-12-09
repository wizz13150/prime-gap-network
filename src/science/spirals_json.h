#pragma once
// Bridge for Ulam & Sacks spirals (channel "spirals"): one spiral of the exact sieve per offered centre, computed off
// the interface thread on request. Every position is computed here; the page only draws.

#include "science/order_nulls_json.h"
#include "science/spirals.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <array>
#include <cmath>
#include <utility>

namespace pgn::science {

inline constexpr std::array<std::pair<const char*, std::uint64_t>, 3> SpiralCentres = {{{"1", 1}, {"41", 41}, {"1e6", 1000001}}};

inline std::uint64_t spiralCentre(const QString& key)
{
    for (const auto& [name, value] : SpiralCentres)
        if (key == QLatin1String(name)) return value;
    return 0;
}

inline QJsonObject spiralsFor(const QString& centre, int worlds = 199)
{
    QJsonObject packet{{"channel", "spirals"}, {"centre", centre}, {"source", "sieve"}};
    const std::uint64_t start = spiralCentre(centre);
    if (!start) {
        packet.insert("status", "unavailable");
        packet.insert("error", "Unknown centre.");
        return packet;
    }
    const auto r = spirals::analyse(start, spirals::DefaultSide, worlds);
    if (!r.error.isEmpty()) {
        packet.insert("status", "unavailable");
        packet.insert("error", r.error);
        return packet;
    }
    const auto round2 = [](double v) { return std::round(v * 100) / 100; };
    // One row per number: n, Ulam x, Ulam y, Sacks x, Sacks y.
    const auto place = [&](const std::vector<std::uint64_t>& numbers) {
        QJsonArray out;
        for (const auto n : numbers) {
            const auto u = spirals::ulam(n - start + 1);
            const auto s = spirals::sacks(n - start + 1);
            out.append(QJsonArray{double(n), double(u.x), double(u.y), round2(s.first), round2(s.second)});
        }
        return out;
    };
    QJsonArray gapStarts;
    for (const auto n : r.gapStarts) gapStarts.append(double(n));
    QJsonArray richest;
    for (const auto& line : r.richest) {
        QJsonArray numbers;
        for (const auto n : line.numbers) numbers.append(double(n));
        richest.append(QJsonObject{{"orientation", line.orientation ? "falling" : "rising"}, {"offset", double(line.offset)},
                                   {"odd", line.odd}, {"primes", line.primes}, {"expected", line.expected}, {"ratio", line.ratio()},
                                   {"numbers", numbers}});
    }
    packet.insert("status", "ready");
    packet.insert("schema", "PGN_NUMBER_LENS_SPIRALS_V1");
    packet.insert("start", double(r.start));
    packet.insert("end", double(r.end));
    packet.insert("side", r.side);
    packet.insert("min_gap", r.minGap);
    packet.insert("primes", place(r.primes));
    packet.insert("random", place(r.randomWorld));
    packet.insert("gap_starts", gapStarts);
    packet.insert("richest", richest);
    packet.insert("best", r.best);
    packet.insert("min_expected", spirals::MinExpected);
    packet.insert("stat", comparisonJson(r.c));
    packet.insert("worlds", worlds);
    packet.insert("model", "Random odd integers, each kept with chance 2 / ln n (the density of primes among odd numbers)");
    return packet;
}

}  // namespace pgn::science
