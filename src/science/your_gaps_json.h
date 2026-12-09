#pragma once
// Bridge for "Your gaps at a glance" (channel "glance"): computed from the same tickets as Extremes per ticket (the
// chain's published gaps, or this computer's own reports), off the interface thread.

#include "science/gap_extremes_json.h"
#include "science/order_nulls_json.h"
#include "science/your_gaps.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace pgn::science {

inline QJsonObject glanceFor(const QString& source, const ExtremeInput& input)
{
    QJsonObject packet{{"channel", "glance"}, {"source", source}, {"counts", input.counts}, {"order_label", input.orderLabel}};
    if (source == "own") packet.insert("label", OwnReportLabel);
    if (!input.error.isEmpty()) {
        packet.insert("status", "unavailable");
        packet.insert("error", input.error.left(300));
        return packet;
    }
    std::vector<glance::Ticket> tickets;
    for (std::size_t i = 0; i < input.tickets.size(); ++i) {
        const auto& t = input.tickets[i];
        if (t.gaps.empty()) continue;
        tickets.push_back({t.gaps.front(), i < input.topLowers.size() ? input.topLowers[i] : QString(),
                           i < input.topMerits.size() ? input.topMerits[i] : std::nan(""), t.order});
    }
    const auto r = glance::analyse(tickets, input.lnX, input.width);
    packet.insert("schema", "PGN_NUMBER_LENS_GLANCE_V1");
    packet.insert("tickets", r.tickets);
    if (!r.error.isEmpty()) {
        packet.insert("status", r.tickets == 0 ? "empty" : "unavailable");
        packet.insert("error", r.error);
        return packet;
    }
    const auto row = [](const glance::Ranked& k) {
        return QJsonObject{{"gap", k.ticket.gap}, {"lower", k.ticket.lower}, {"merit", finiteOrNull(k.ticket.merit)},
                           {"order", finiteOrNull(k.ticket.order)}, {"p_cramer", finiteOrNull(k.pCramer)}, {"p_granville", finiteOrNull(k.pGranville)}};
    };
    QJsonArray unusual, byMerit;
    for (const auto& k : r.unusual) unusual.append(row(k));
    for (const auto& k : r.byMerit) byMerit.append(row(k));
    packet.insert("status", "ready");
    packet.insert("ln_x", finiteOrNull(r.lnX));
    packet.insert("width", finiteOrNull(r.width));
    packet.insert("gaps_per_ticket", finiteOrNull(r.gapsPerTicket));
    packet.insert("unusual", unusual);
    packet.insert("by_merit", byMerit);
    packet.insert("largest", row(r.largest));
    packet.insert("best_of_all", finiteOrNull(r.bestOfAll));
    packet.insert("best_sigmas", finiteOrNull(r.bestSigmas));
    packet.insert("best_zone", QString::fromLatin1(r.bestZone));
    packet.insert("beyond_20", r.beyond20);
    packet.insert("mean_p", finiteOrNull(r.meanP));
    packet.insert("model", "Simulated tickets of the same size at the same height: Cramer (chance alone) and Granville (after the sieve by the small primes)");
    return packet;
}

}  // namespace pgn::science
