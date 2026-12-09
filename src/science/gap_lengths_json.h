#pragma once
// Bridge for "Gap length histogram" (channel "lengths"): computed from the same input as "Extremes per ticket"
// (the chain's published gaps, or this computer's own reports), off the interface thread.

#include "science/gap_extremes_json.h"
#include "science/gap_lengths.h"
#include "science/order_nulls_json.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace pgn::science {

inline QJsonObject lengthsFor(const QString& source, const ExtremeInput& input, int worlds = 199,
                              std::uint64_t seed = lengths::DefaultSeed)
{
    QJsonObject packet{{"channel", "lengths"}, {"source", source}, {"counts", input.counts}};
    if (source == "own") packet.insert("label", OwnReportLabel);
    if (!input.error.isEmpty()) {
        packet.insert("status", "unavailable");
        packet.insert("error", input.error.left(300));
        return packet;
    }
    const auto r = lengths::analyse(input.tickets, input.lnX, worlds, seed);
    packet.insert("schema", "PGN_NUMBER_LENS_LENGTHS_V1");
    packet.insert("gaps", r.gaps);
    packet.insert("ln_x", finiteOrNull(r.lnX));
    if (!r.error.isEmpty()) {
        packet.insert("status", r.gaps == 0 ? "empty" : "too_few");
        packet.insert("error", r.error);
        return packet;
    }
    QJsonArray bins;
    for (const auto& b : r.bins)
        bins.append(QJsonObject{{"from", b.from}, {"to", b.to}, {"observed", b.observed}, {"granville", finiteOrNull(b.granville)},
                                {"low", finiteOrNull(b.low)}, {"high", finiteOrNull(b.high)}, {"cramer", finiteOrNull(b.cramer)}});
    auto looks = nulls::correctLooks({{"six", r.six.p}, {"excess", r.meanExcess.p}});
    const auto row = [&](const nulls::Comparison& c, const nulls::Look& look, double granville, double cramer) {
        auto out = comparisonJson(c);
        double s = look.adjustedSigmas;
        if (c.sigmas < 0 && std::isfinite(s)) s = -s;
        out.insert("adjusted_sigmas", finiteOrNull(s));
        out.insert("adjusted_zone", QString::fromLatin1(nulls::zoneName(look.zone)));
        out.insert("granville", finiteOrNull(granville));
        out.insert("cramer", finiteOrNull(cramer));
        return out;
    };
    packet.insert("status", "ready");
    packet.insert("null_gaps", r.nullGaps);
    packet.insert("sieve_limit", r.sieveLimit);
    packet.insert("seed", QString::number(seed));
    packet.insert("worlds", worlds);
    packet.insert("model", "Granville: sieve by the primes up to ln x, then chance; Cramer: chance alone");
    packet.insert("six", row(r.six, looks[0], r.sixGranville, r.sixCramer));
    packet.insert("excess", row(r.meanExcess, looks[1], r.excessGranville, r.excessCramer));
    packet.insert("odd_cramer", finiteOrNull(r.oddCramer));
    packet.insert("bins", bins);
    QJsonArray residues;
    for (std::size_t k = 0; k < 6; ++k)
        residues.append(QJsonObject{{"residue", int(k)}, {"observed", finiteOrNull(r.residue[k])},
                                    {"granville", finiteOrNull(r.residueGranville[k])}, {"cramer", finiteOrNull(r.residueCramer[k])}});
    packet.insert("residues", residues);
    return packet;
}

}  // namespace pgn::science
