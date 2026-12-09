#pragma once
// Bridge for the null model of the live "Disclosure delays" (channel "nulls", view "delays").
// The page sends [registration height, delay] for each settled report it draws; Horizon answers with the
// page's own key.

#include "science/delay_nulls.h"
#include "science/order_nulls_json.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <optional>

namespace pgn::science {

struct DelayRequest {
    std::vector<std::pair<std::int64_t, std::int64_t>> reports;
    int generation = 0;
    QString key;
};

inline std::optional<DelayRequest> delayRequest(const QJsonObject& message)
{
    DelayRequest request;
    const auto generation = message.value("generation");
    const auto key = message.value("key").toString();
    const auto pairs = message.value("pairs").toArray();
    if (!generation.isDouble() || key.isEmpty() || key.size() > 200 || pairs.isEmpty() ||
        std::size_t(pairs.size()) > delays::MaxReports) return std::nullopt;
    for (const auto& value : pairs) {
        const auto pair = value.toArray();
        if (pair.size() != 2 || !pair[0].isDouble() || !pair[1].isDouble()) return std::nullopt;
        const double height = pair[0].toDouble(), delay = pair[1].toDouble();
        if (height < 0 || delay < 0 || height > 9e15 || delay > 9e15 || height != std::floor(height) || delay != std::floor(delay))
            return std::nullopt;
        request.reports.emplace_back(std::int64_t(height), std::int64_t(delay));
    }
    request.generation = generation.toInt();
    request.key = key;
    return request;
}

inline QJsonObject delayNullPacket(const DelayRequest& request, int worlds = nulls::DefaultWorlds, std::uint64_t seed = nulls::DefaultSeed)
{
    const auto result = delays::test(request.reports, worlds, seed);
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
