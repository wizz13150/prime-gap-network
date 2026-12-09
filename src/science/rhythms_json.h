#pragma once
// Bridge for "Rhythms along a ticket" (channel "rhythms"): the 100 positional counts of this computer's own reports.
// The chain publishes one fingerprint per report, not its counts, so the chain source says so and stops.

#include "science/gap_extremes_json.h"
#include "science/order_nulls_json.h"
#include "science/rhythms.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace pgn::science {

inline QJsonObject rhythmsFor(const QString& source, const ExtremeInput& input, int worlds = 199, int spectrumWorlds = 1000,
                              std::uint64_t seed = rhythms::DefaultSeed)
{
    QJsonObject packet{{"channel", "rhythms"}, {"source", source}, {"counts", input.counts}};
    if (source == "own") packet.insert("label", OwnReportLabel);
    if (source != "own") {
        packet.insert("status", "unavailable");
        packet.insert("error", "The chain publishes one fingerprint per report, not its 100 counts: only your own reports have them.");
        return packet;
    }
    if (!input.error.isEmpty()) {
        packet.insert("status", "unavailable");
        packet.insert("error", input.error.left(300));
        return packet;
    }
    const auto r = rhythms::analyse(input.positional, worlds, spectrumWorlds, seed, input.positionalWheel);
    packet.insert("schema", "PGN_NUMBER_LENS_RHYTHMS_V1");
    packet.insert("tickets", r.tickets);
    packet.insert("offered", r.offered);
    packet.insert("flat", r.flat);
    packet.insert("sampled", r.sampled);
    packet.insert("max_tickets", int(rhythms::MaxTickets));
    if (!r.error.isEmpty()) {
        packet.insert("status", r.tickets == 0 ? "empty" : "too_few");
        packet.insert("error", r.error);
        packet.insert("min_tickets", rhythms::MinTickets);
        return packet;
    }
    const auto array = [](const auto& v) {
        QJsonArray out;
        for (const double x : v) out.append(finiteOrNull(x));
        return out;
    };
    const auto verdict = [](const rhythms::Verdict& v) {
        auto c = comparisonJson(v.c);
        double a = v.adjustedSigmas;
        if (v.c.sigmas < 0 && std::isfinite(a)) a = -a;
        c.insert("adjusted_sigmas", finiteOrNull(a));
        c.insert("adjusted_zone", QString::fromLatin1(v.adjustedZone));
        return c;
    };
    const auto recurrence = [](const rhythms::Recurrence& q) {
        return QJsonObject{{"rate", finiteOrNull(q.rate)}, {"determinism", finiteOrNull(q.determinism)}};
    };
    packet.insert("status", "ready");
    packet.insert("segments", rhythms::Segments);
    packet.insert("mean_count", finiteOrNull(r.meanCount));
    packet.insert("power", array(r.power));
    packet.insert("power_high", array(r.powerHigh));
    packet.insert("ceiling", finiteOrNull(r.ceiling));
    packet.insert("peak", r.peak);
    packet.insert("acf", array(r.acf));
    packet.insert("acf_low", array(r.acfLow));
    packet.insert("acf_high", array(r.acfHigh));
    packet.insert("acf_peak", r.acfPeak);
    packet.insert("recurrence", recurrence(r.recurrence));
    packet.insert("shuffled_recurrence", recurrence(r.shuffledRecurrence));
    packet.insert("phase_recurrence", recurrence(r.phaseRecurrence));
    packet.insert("example", array(r.example));
    packet.insert("stats", QJsonObject{{"spectrum", verdict(r.spectrumPeak)}, {"acf", verdict(r.acfLargest)},
                                       {"determinism", verdict(r.determinismShuffled)}, {"determinism_phase", verdict(r.determinismPhase)}});
    packet.insert("wheel", r.wheel);
    if (r.wheel) {
        auto stats = packet.value("stats").toObject();
        stats.insert("spectrum_wheel", verdict(r.residualSpectrum));
        packet.insert("stats", stats);
        packet.insert("wheel_power", array(r.wheelPower));
        packet.insert("residual_power", array(r.residualPower));
        packet.insert("residual_ceiling", finiteOrNull(r.residualCeiling));
        packet.insert("wheel_peak", r.wheelPeak);
        packet.insert("residual_peak", r.residualPeak);
        packet.insert("wheel_modulus", QString::number(rhythms::WheelModulus));
    }
    packet.insert("worlds", worlds);
    packet.insert("spectrum_worlds", spectrumWorlds);
    packet.insert("seed", QString::number(seed));
    packet.insert("model", "The same counts shuffled within each ticket; for the recurrence also the same spectrum with random phases");
    return packet;
}

}  // namespace pgn::science
