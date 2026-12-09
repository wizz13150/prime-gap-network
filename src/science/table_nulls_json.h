#pragma once
// Bridge for the null model of the live "Distribution matrix" (channel "nulls", view "matrix-live").
// The page sends the table it draws; Horizon checks it, measures it against random tables on a worker
// thread and answers with the page's own key, so an answer for an older table is never drawn.

#include "science/order_nulls_json.h"
#include "science/table_nulls.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <optional>

namespace pgn::science {

struct TableRequest {
    tables::Grid grid;
    int generation = 0;
    QString key;
};

inline std::optional<TableRequest> tableRequest(const QJsonObject& message)
{
    TableRequest request;
    const auto generation = message.value("generation");
    const auto key = message.value("key").toString();
    if (!generation.isDouble() || key.isEmpty() || key.size() > 4000) return std::nullopt;
    request.generation = generation.toInt();
    request.key = key;
    const auto rows = message.value("grid").toArray();
    for (const auto& value : rows) {
        std::vector<std::int64_t> row;
        for (const auto& cell : value.toArray()) {
            if (!cell.isDouble() || cell.toDouble() != double(cell.toInteger())) return std::nullopt;
            row.push_back(cell.toInteger());
        }
        request.grid.push_back(std::move(row));
    }
    if (!tables::valid(request.grid)) return std::nullopt;
    return request;
}

inline QJsonObject tableNullPacket(const TableRequest& request, int worlds = nulls::DefaultWorlds,
                                   std::uint64_t seed = nulls::DefaultSeed)
{
    const auto result = tables::test(request.grid, worlds, seed);
    QJsonArray cells;
    for (std::size_t i = 0; i < result.cells.size(); ++i) {
        auto cell = comparisonJson(result.cells[i]);
        const auto& look = result.corrected[i];
        cell.insert("adjusted_sigmas", finiteOrNull(look.adjustedSigmas));
        cell.insert("adjusted_zone", QString::fromLatin1(nulls::zoneName(look.zone)));
        cells.append(cell);
    }
    return {{"channel", "nulls"}, {"view", "matrix-live"}, {"status", "ready"}, {"generation", request.generation},
            {"key", request.key}, {"model", "Shuffle · same row and column totals"}, {"seed", QString::number(seed)},
            {"overall", comparisonJson(result.overall)}, {"cells", cells}, {"looks", int(result.cells.size())}};
}

}  // namespace pgn::science
