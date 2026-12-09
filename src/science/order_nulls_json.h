#pragma once
// Bridge packet for the null model of "Numerical and chain order" (channel "nulls", view "two-orders").
// Built on a worker thread from the same verified snapshot the page draws; the page only draws it.

#include "science/order_nulls.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace pgn::science {

inline QJsonValue finiteOrNull(double v) { return std::isfinite(v) ? QJsonValue(v) : QJsonValue(QJsonValue::Null); }

inline QJsonObject comparisonJson(const nulls::Comparison& c)
{
    return {{"observed", finiteOrNull(c.observed)}, {"worlds", c.worlds},     {"mean", finiteOrNull(c.mean)}, {"spread", finiteOrNull(c.spread)},
            {"low", finiteOrNull(c.low)},           {"high", finiteOrNull(c.high)}, {"p", finiteOrNull(c.p)},
            {"sigmas", finiteOrNull(c.sigmas)},     {"floor_sigmas", finiteOrNull(c.floorSigmas)},
            {"at_floor", c.atFloor},                {"zone", QString::fromLatin1(nulls::zoneName(c.zone))}};
}

// One comparison per chain order the page offers. Rows without a block for that order are left out, as
// the page leaves them out.
inline QJsonObject orderNullPacket(const QJsonObject& snapshot, int generation, int worlds = nulls::DefaultWorlds,
                                   std::uint64_t seed = nulls::DefaultSeed)
{
    struct Row {
        std::string start;
        double registered;
        double settled;  // NaN: not settled
    };
    std::vector<Row> rows;
    for (const auto& value : snapshot.value("rows").toArray()) {
        const auto row = value.toObject();
        const auto settled = row.value("settled");
        rows.push_back({row.value("start").toString().toStdString(), double(row.value("registered").toInteger()),
                        settled.isDouble() ? double(settled.toInteger()) : extremes::NaN});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return orders::decimalLess(a.start, b.start); });
    QJsonObject by;
    for (const auto& [key, settledOrder] : {std::pair{"registered", false}, std::pair{"settled", true}}) {
        std::vector<double> blocks;
        for (const auto& row : rows) {
            const double block = settledOrder ? row.settled : row.registered;
            if (std::isfinite(block)) blocks.push_back(block);
        }
        auto entry = comparisonJson(orders::test(blocks, worlds, seed));
        entry.insert("reports", int(blocks.size()));
        by.insert(QString::fromLatin1(key), entry);
    }
    return {{"channel", "nulls"}, {"view", "two-orders"}, {"status", "ready"}, {"generation", generation},
            {"model", "Shuffle · same blocks, random order"}, {"seed", QString::number(seed)}, {"by", by}};
}

}  // namespace pgn::science
