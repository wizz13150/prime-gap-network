#pragma once
// Bridge for "Residue maps" (channel "residues"): computed from the same gaps as Extremes per ticket (the chain's
// published gaps, or this computer's own reports), with their exact lower primes, off the interface thread.

#include "science/gap_extremes_json.h"
#include "science/order_nulls_json.h"
#include "science/residue_maps.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace pgn::science {

inline QJsonObject residuesFor(const QString& source, const ExtremeInput& input, int worlds = 199,
                               std::uint64_t seed = residues::DefaultSeed)
{
    QJsonObject packet{{"channel", "residues"}, {"source", source}, {"counts", input.counts}};
    if (source == "own") packet.insert("label", OwnReportLabel);
    if (!input.error.isEmpty()) {
        packet.insert("status", "unavailable");
        packet.insert("error", input.error.left(300));
        return packet;
    }
    const auto r = residues::analyse(input.pairs, worlds, seed);
    packet.insert("schema", "PGN_NUMBER_LENS_RESIDUES_V1");
    packet.insert("pairs", r.pairs);
    packet.insert("offered", r.offered);
    packet.insert("skipped", r.skipped);
    packet.insert("sampled", r.sampled);
    if (!r.error.isEmpty()) {
        packet.insert("status", r.pairs == 0 ? "empty" : "too_few");
        packet.insert("error", r.error);
        packet.insert("min_pairs", residues::MinPairs);
        return packet;
    }
    QJsonArray maps;
    static const char* names[] = {"allowed", "interior"};
    for (const auto& m : r.maps) {
        QJsonArray cells;
        for (int i = 0; i < m.q * m.q; ++i)
            cells.append(QJsonArray{i / m.q, i % m.q, m.permitted[std::size_t(i)] ? 1 : 0, m.observed[std::size_t(i)],
                                    finiteOrNull(m.fits[0].expected[std::size_t(i)]), finiteOrNull(m.fits[1].expected[std::size_t(i)])});
        QJsonArray fits;
        for (int k = 0; k < residues::Models; ++k) {
            const auto& f = m.fits[std::size_t(k)];
            auto chi = comparisonJson(f.chi);
            double s = f.adjustedSigmas;
            if (f.chi.sigmas < 0 && std::isfinite(s)) s = -s;
            chi.insert("adjusted_sigmas", finiteOrNull(s));
            chi.insert("adjusted_zone", QString::fromLatin1(f.adjustedZone));
            fits.append(QJsonObject{{"model", names[k]}, {"chi_square", finiteOrNull(f.chiSquare)}, {"chi", chi},
                                    {"top", QJsonObject{{"p", f.topP}, {"g", f.topG}, {"z", finiteOrNull(f.topZ)}}}});
        }
        maps.append(QJsonObject{{"q", m.q}, {"cells", cells}, {"forbidden_observed", m.forbiddenObserved}, {"fits", fits}});
    }
    packet.insert("status", "ready");
    packet.insert("worlds", worlds);
    packet.insert("seed", QString::number(seed));
    packet.insert("ln_p", finiteOrNull(r.lnP));
    packet.insert("cell_fields", QJsonArray{"p mod q", "g mod q", "allowed", "observed", "expected (allowed)", "expected (interior)"});
    packet.insert("models", QJsonObject{
        {"allowed", "Hardy-Littlewood, first order: given its gap, a pair's class is uniform among the classes that gap allows"},
        {"interior", "With the composite interior (Lemke Oliver and Soundararajan): each allowed class weighted by the chance that "
                     "the numbers inside the gap that could still be prime are not"}});
    packet.insert("maps", maps);
    return packet;
}

}  // namespace pgn::science
