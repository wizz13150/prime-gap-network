#pragma once
// Bridge for Gap after gap and Three gaps in a row (channel "consecutive"): one window of the exact sieve, chosen
// among fixed heights, computed off the interface thread on request.

#include "science/consecutive_gaps.h"
#include "science/order_nulls_json.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <array>
#include <utility>

namespace pgn::science {

// The windows offered: 10 million integers from each height.
inline constexpr std::array<std::pair<const char*, std::uint64_t>, 4> ConsecutiveHeights = {{
    {"7", 7}, {"1e9", 1000000000ull}, {"1e12", 1000000000000ull}, {"1e15", 1000000000000000ull}}};

inline std::uint64_t consecutiveHeight(const QString& key)
{
    for (const auto& [name, value] : ConsecutiveHeights)
        if (key == QLatin1String(name)) return value;
    return 0;
}

inline QJsonObject consecutiveFor(const QString& height, int worlds = 199, std::uint64_t seed = consecutive::DefaultSeed)
{
    QJsonObject packet{{"channel", "consecutive"}, {"height", height}, {"source", "sieve"}};
    const std::uint64_t start = consecutiveHeight(height);
    if (!start) {
        packet.insert("status", "unavailable");
        packet.insert("error", "Unknown height.");
        return packet;
    }
    const auto r = consecutive::analyse(start, consecutive::DefaultWidth, worlds, seed);
    packet.insert("start", QString::number(r.start));
    packet.insert("width", QString::number(r.width));
    packet.insert("primes", double(r.primes));
    if (!r.error.isEmpty()) {
        packet.insert("status", "unavailable");
        packet.insert("error", r.error);
        return packet;
    }
    const auto array = [](const auto& v) {
        QJsonArray out;
        for (const double x : v) out.append(finiteOrNull(x));
        return out;
    };
    const auto matrix = [&](const std::vector<std::vector<double>>& m) {
        QJsonArray out;
        for (const auto& row : m) out.append(array(row));
        return out;
    };
    const auto verdict = [](const nulls::Comparison& c, double adjusted, const char* zone) {
        auto o = comparisonJson(c);
        if (c.sigmas < 0 && std::isfinite(adjusted)) adjusted = -adjusted;
        o.insert("adjusted_sigmas", finiteOrNull(adjusted));
        o.insert("adjusted_zone", QString::fromLatin1(zone));
        return o;
    };
    QJsonArray transitions;
    for (const auto& t : r.transitions) {
        QJsonArray classes;
        for (const int a : t.classes) classes.append(a);
        transitions.append(QJsonObject{{"q", t.q}, {"classes", classes}, {"observed", matrix(t.observed)},
                                       {"independent", matrix(t.independent)}, {"from_gaps", matrix(t.fromGaps)},
                                       {"same", t.same}, {"same_independent", t.sameIndependent}, {"same_from_gaps", t.sameFromGaps},
                                       {"stat", verdict(t.c, t.adjustedSigmas, t.adjustedZone)}});
    }
    QJsonArray triples;
    for (const auto& [key, count] : r.triples) triples.append(QJsonArray{key[0], key[1], key[2], count, QString::number(r.firstTriples.at(key))});
    packet.insert("status", "ready");
    packet.insert("schema", "PGN_NUMBER_LENS_CONSECUTIVE_V1");
    packet.insert("first", QString::number(r.first));
    packet.insert("last", QString::number(r.last));
    packet.insert("max_gap", consecutive::MaxGap);
    packet.insert("max_triple_gap", consecutive::MaxTripleGap);
    packet.insert("gap_counts", array(r.gapCounts));
    packet.insert("longer_gaps", r.longerGaps);
    packet.insert("transitions", transitions);
    packet.insert("pairs", matrix(r.pairs));
    packet.insert("pair_total", r.pairTotal);
    packet.insert("pairs_forbidden", r.pairsForbidden);
    packet.insert("pairs_forbidden_shuffled", r.pairsForbiddenShuffled);
    packet.insert("triples", triples);
    packet.insert("triples_total", r.triplesTotal);
    packet.insert("triples_forbidden", r.triplesForbidden);
    packet.insert("triples_forbidden_shuffled", r.triplesForbiddenShuffled);
    packet.insert("lag1", finiteOrNull(r.lag1));
    packet.insert("same_gap", finiteOrNull(r.sameGap));
    packet.insert("same_gap_shuffled", finiteOrNull(r.sameGapShuffled));
    packet.insert("stats", QJsonObject{{"lag1", verdict(r.lag1Verdict.c, r.lag1Verdict.adjustedSigmas, r.lag1Verdict.adjustedZone)},
                                       {"same_gap", verdict(r.sameGapVerdict.c, r.sameGapVerdict.adjustedSigmas, r.sameGapVerdict.adjustedZone)},
                                       {"forbidden_pairs", verdict(r.forbiddenPairs.c, r.forbiddenPairs.adjustedSigmas, r.forbiddenPairs.adjustedZone)},
                                       {"forbidden_triples", verdict(r.forbiddenTriples.c, r.forbiddenTriples.adjustedSigmas, r.forbiddenTriples.adjustedZone)}});
    packet.insert("worlds", worlds);
    packet.insert("seed", QString::number(seed));
    packet.insert("model", "The same residues, or the same gaps, shuffled; and each residue's successor drawn with the window's gap lengths");
    return packet;
}

}  // namespace pgn::science
