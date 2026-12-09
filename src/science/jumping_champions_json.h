#pragma once
// Bridge for "Jumping champions" (channel "champions"): the exact sieve and the Hardy-Littlewood prediction,
// computed by Horizon off the interface thread when the view opens.

#include "science/jumping_champions.h"
#include "science/order_nulls_json.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace pgn::science {

// The sieve does not depend on the chain: Horizon keeps one packet and only adds the height of your tickets.
inline QJsonObject championsWithHeight(QJsonObject packet, double yourLnX)
{
    if (packet.value("status") != "ready") return packet;
    if (std::isfinite(yourLnX) && yourLnX > 1) {
        packet.insert("your_ln_x", yourLnX);
        packet.insert("your_champion", champions::predictedChampion(yourLnX));
    } else {
        packet.insert("your_ln_x", QJsonValue::Null);
        packet.remove("your_champion");
    }
    return packet;
}

inline QJsonObject championsPacket(std::uint64_t limit = champions::AppLimit,
                                   double yourLnX = std::numeric_limits<double>::quiet_NaN())
{
    const auto r = champions::analyse(limit, yourLnX);
    QJsonObject packet{{"channel", "champions"}, {"limit", QString::number(limit)}};
    if (!r.error.isEmpty()) {
        packet.insert("status", "unavailable");
        packet.insert("error", r.error);
        return packet;
    }
    QJsonArray lengths;
    for (int k = 1; k <= champions::Lengths; ++k) lengths.append(2 * k);
    QJsonArray checkpoints;
    for (const auto& c : r.checkpoints) {
        QJsonArray counts, predicted, crowned;
        for (const auto n : c.counts) counts.append(double(n));
        for (const auto v : c.predicted) predicted.append(finiteOrNull(v));
        for (const auto d : c.champions) crowned.append(d);
        checkpoints.append(QJsonObject{{"x", c.x}, {"primes", double(c.primes)}, {"counts", counts}, {"predicted", predicted},
                                       {"champions", crowned}, {"predicted_champion", c.predictedChampion}});
    }
    QJsonArray transitions;
    for (const auto& t : r.transitions)
        transitions.append(QJsonObject{{"from", t.from}, {"to", t.to}, {"ln_x", finiteOrNull(t.lnX)},
                                       {"log10_x", finiteOrNull(t.lnX / std::log(10.0))}});
    packet.insert("schema", "PGN_NUMBER_LENS_CHAMPIONS_V1");
    packet.insert("status", "ready");
    packet.insert("primes", double(r.primes));
    packet.insert("longer", double(r.longer));
    packet.insert("lengths", lengths);
    packet.insert("checkpoints", checkpoints);
    packet.insert("transitions", transitions);
    packet.insert("model", "Hardy-Littlewood, first order: S(d) times the integral of exp(-d / ln t) / ln^2 t");
    return championsWithHeight(packet, r.yourLnX);
}

}  // namespace pgn::science
