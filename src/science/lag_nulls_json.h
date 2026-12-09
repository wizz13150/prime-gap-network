#pragma once
// Bridge for the null model of the live "Recurrence fingerprint" (channel "nulls", view "fingerprint-live").
// The page sends the revealed / not revealed positions it draws as a string of 0 and 1; Horizon answers with
// the page's own key.

#include "science/lag_nulls.h"
#include "science/order_nulls_json.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <optional>

namespace pgn::science {

struct LagRequest {
    std::vector<std::uint8_t> mask;
    int generation = 0;
    QString key;
};

inline std::optional<LagRequest> lagRequest(const QJsonObject& message)
{
    LagRequest request;
    const auto generation = message.value("generation");
    const auto key = message.value("key").toString();
    const auto mask = message.value("mask").toString();
    if (!generation.isDouble() || key.isEmpty() || key.size() > 200 || mask.size() < 3 ||
        mask.size() > qsizetype(lags::MaxPositions)) return std::nullopt;
    for (const QChar c : mask) {
        if (c != QLatin1Char('0') && c != QLatin1Char('1')) return std::nullopt;
        request.mask.push_back(c == QLatin1Char('1') ? 1 : 0);
    }
    request.generation = generation.toInt();
    request.key = key;
    return request;
}

inline QJsonObject lagNullPacket(const LagRequest& request, int worlds = nulls::DefaultWorlds, std::uint64_t seed = nulls::DefaultSeed)
{
    const auto result = lags::test(request.mask, worlds, seed);
    QJsonArray rows;
    for (const auto& lag : result.lags) {
        auto row = comparisonJson(lag.comparison);
        row.insert("k", lag.k);
        row.insert("adjusted_sigmas", finiteOrNull(lag.corrected.adjustedSigmas));
        row.insert("adjusted_zone", QString::fromLatin1(nulls::zoneName(lag.corrected.zone)));
        rows.append(row);
    }
    return {{"channel", "nulls"}, {"view", "fingerprint-live"}, {"status", "ready"}, {"generation", request.generation},
            {"key", request.key}, {"model", "Shuffle · same revealed tickets, random places"}, {"seed", QString::number(seed)},
            {"revealed", result.revealed}, {"positions", result.positions}, {"lags", rows}};
}

}  // namespace pgn::science
