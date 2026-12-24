#pragma once
// Bridge for the null model of the live "Disclosure delays" (channel "nulls", view "delays").
// The page only names its picture: Horizon reads the delays in the reports it holds, however many, and answers with the
// page's own key.

#include "science/delay_nulls.h"
#include "science/order_nulls_json.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <optional>

namespace pgn::science {

struct DelayRequest {
    int generation = 0;
    QString key;
};

inline std::optional<DelayRequest> delayRequest(const QJsonObject& message)
{
    DelayRequest request;
    const auto generation = message.value("generation");
    const auto key = message.value("key").toString();
    if (!generation.isDouble() || key.isEmpty() || key.size() > 200) return std::nullopt;
    request.generation = generation.toInt();
    request.key = key;
    return request;
}

// [registration height, delay in blocks] of every settled report of a disclosure snapshot.
inline std::vector<std::pair<std::int64_t, std::int64_t>> settledDelays(const QJsonObject& snapshot)
{
    std::vector<std::pair<std::int64_t, std::int64_t>> out;
    for (const auto& value : snapshot.value("rows").toArray()) {
        const auto row = value.toObject();
        const auto registered = row.value("registered").toInteger(-1), settled = row.value("settled").toInteger(-1);
        if (registered >= 0 && settled >= registered) out.emplace_back(registered, settled - registered);
    }
    return out;
}

inline QJsonObject delayNullPacket(const DelayRequest& request, const std::vector<std::pair<std::int64_t, std::int64_t>>& reports,
                                   int worlds = nulls::DefaultWorlds, std::uint64_t seed = nulls::DefaultSeed)
{
    const auto result = delays::test(reports, worlds, seed);
    const auto row = [](const nulls::Comparison& c, const nulls::Look& look) {
        auto out = comparisonJson(c);
        out.insert("adjusted_sigmas", finiteOrNull(look.adjustedSigmas));
        out.insert("adjusted_zone", QString::fromLatin1(nulls::zoneName(look.zone)));
        return out;
    };
    return {{"channel", "nulls"}, {"view", "delays"}, {"status", "ready"}, {"generation", request.generation},
            {"key", request.key}, {"model", "Shuffle · same block delays, random order"}, {"seed", QString::number(seed)},
            {"blocks", result.blocks}, {"reports", result.reports},
            {"drift", row(result.drift, result.driftLook)}, {"clustering", row(result.clustering, result.clusteringLook)}};
}

}  // namespace pgn::science
