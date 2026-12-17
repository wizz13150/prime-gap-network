#pragma once
// Bridge for Spot the real data (channel "lineup") and the Surprise board (channel "surprise").

#include "science/confidence.h"
#include "science/order_nulls_json.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <cmath>

namespace pgn::science {

inline QJsonObject lineupFor(const QString& kind, const QString& seedText)
{
    QJsonObject packet{{"channel", "lineup"}, {"kind", kind}, {"seed", seedText}};
    bool ok = false;
    const std::uint64_t seed = seedText.toULongLong(&ok);
    if (!ok || seedText.size() > 20) {
        packet.insert("status", "unavailable");
        packet.insert("error", "The seed is not a number.");
        return packet;
    }
    const auto l = confidence::lineup(kind, seed);
    if (!l.error.isEmpty()) {
        packet.insert("status", "unavailable");
        packet.insert("error", l.error);
        return packet;
    }
    QJsonArray panels;
    for (const auto& picture : l.panels) {
        QJsonArray row;
        for (const double v : picture) row.append(std::round(v * 1e6) / 1e6);
        panels.append(row);
    }
    packet.insert("status", "ready");
    packet.insert("schema", "PGN_NUMBER_LENS_LINEUP_V1");
    packet.insert("panels", panels);
    packet.insert("answer", l.answer);
    packet.insert("start", double(confidence::LineupStart));
    packet.insert("width", double(confidence::LineupWidth));
    packet.insert("model", kind == QLatin1String("lengths") ? "Cramér · each integer independently prime with probability 1 / ln n"
                                                             : "Shuffle · the same gaps, in a random order");
    return packet;
}

// The page sends every verdict it holds: {key, label, p}. Holm across all of them.
inline QJsonObject surpriseFor(const QJsonArray& looks)
{
    std::vector<confidence::Look> in;
    for (const auto& v : looks) {
        const auto o = v.toObject();
        const auto p = o.value("p");
        if (!p.isDouble() || !(p.toDouble() > 0) || p.toDouble() > 1) continue;
        in.push_back({o.value("key").toString().left(120), o.value("label").toString().left(200), p.toDouble()});
        if (in.size() >= 500) break;
    }
    QJsonArray out;
    for (const auto& l : confidence::board(in))
        out.append(QJsonObject{{"key", l.key}, {"label", l.label}, {"p", l.p}, {"sigmas", finiteOrNull(l.sigmas)},
                               {"adjusted_p", finiteOrNull(l.adjustedP)}, {"adjusted_sigmas", finiteOrNull(l.adjustedSigmas)},
                               {"zone", QString::fromLatin1(l.zone)}});
    return {{"channel", "surprise"}, {"status", "ready"}, {"looks", out}, {"count", int(in.size())}};
}

}  // namespace pgn::science
