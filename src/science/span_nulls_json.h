#pragma once
// Bridge for the null model of the live "Disclosure span" (channel "nulls", view "disclosure-span").
// The page sends what it measures in ticket widths (span, covered positions, largest break, number of
// breaks); Horizon answers with the page's own key.

#include "science/order_nulls_json.h"
#include "science/span_nulls.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <optional>

namespace pgn::science {

struct SpanRequest {
    std::int64_t cells = 0, covered = 0, largest = 0, count = 0;
    int generation = 0;
    QString key;
};

inline std::optional<SpanRequest> spanRequest(const QJsonObject& message)
{
    const auto number = [&](const char* name) -> std::optional<std::int64_t> {
        const auto text = message.value(QLatin1String(name)).toString();
        if (text.isEmpty() || text.size() > 15) return std::nullopt;
        bool ok = false;
        const auto v = text.toLongLong(&ok);
        if (!ok || v < 0) return std::nullopt;
        return v;
    };
    const auto generation = message.value("generation");
    const auto key = message.value("key").toString();
    const auto cells = number("cells"), covered = number("covered"), largest = number("largest"), count = number("breaks");
    if (!generation.isDouble() || key.isEmpty() || key.size() > 200 || !cells || !covered || !largest || !count) return std::nullopt;
    if (*cells < 3 || *cells > spans::MaxCells || *covered < 2 || *covered > *cells || *covered > spans::MaxCovered ||
        *largest > *cells || *count > *cells)
        return std::nullopt;
    return SpanRequest{*cells, *covered, *largest, *count, generation.toInt(), key};
}

inline QJsonObject spanNullPacket(const SpanRequest& request, int worlds = -1, std::uint64_t seed = nulls::DefaultSeed)
{
    const auto result = spans::test(request.cells, request.covered, request.largest, request.count, worlds, seed);
    auto looks = nulls::correctLooks({{"largest", result.largest.p}, {"breaks", result.count.p}});
    const auto row = [&](const nulls::Comparison& c, nulls::Look look) {
        auto out = comparisonJson(c);
        double s = look.adjustedSigmas;
        if (c.sigmas < 0 && std::isfinite(s)) s = -s;
        out.insert("adjusted_sigmas", finiteOrNull(s));
        out.insert("adjusted_zone", QString::fromLatin1(nulls::zoneName(look.zone)));
        return out;
    };
    return {{"channel", "nulls"}, {"view", "disclosure-span"}, {"status", "ready"}, {"generation", request.generation},
            {"key", request.key}, {"model", "Same revealed work, random places in the span"}, {"seed", QString::number(seed)},
            {"worlds", result.worlds}, {"largest", row(result.largest, looks[0])}, {"breaks", row(result.count, looks[1])}};
}

}  // namespace pgn::science
