#pragma once
// Your gaps at a glance (study of 9 Dec 2026, step 9): your records, and how unusual each ticket's largest gap
// is. Null model: simulated tickets of the same size at the same height. A ticket holds about width / ln x gaps;
// under a model where one gap reaches h with probability T(h), its largest reaches g with probability
// 1 - (1 - T(g))^(width / ln x): the share of simulated tickets that do at least as well ("1 in N tickets").
// Two models, as everywhere in Number Lens: Cramer (chance alone) and Granville (after the sieve by the small
// primes). The most unusual of many tickets is judged as the best of that many (Sidak).

#include "science/gap_lengths.h"
#include "science/null_models.h"

#include <QString>

#include <algorithm>
#include <cmath>
#include <vector>

namespace pgn::science::glance {

inline constexpr int Records = 12;

struct Ticket {
    double gap = 0;
    QString lower;            // exact decimal
    double merit = std::nan("");
    double order = 0;         // block of first publication, or position on the number line
};

struct Ranked {
    Ticket ticket;
    double pCramer = std::nan(""), pGranville = std::nan("");  // share of simulated tickets doing at least as well
};

struct Result {
    int tickets = 0;
    double lnX = std::nan(""), width = std::nan(""), gapsPerTicket = std::nan("");
    std::vector<Ranked> unusual;   // most unusual first (Granville), at most Records
    std::vector<Ranked> byMerit;   // highest merit first, at most Records
    Ranked largest;                // the largest gap of all
    double bestOfAll = std::nan("");  // chance that the best of this many simulated tickets is as unusual
    double bestSigmas = std::nan("");
    const char* bestZone = "";
    int beyond20 = 0;              // tickets rarer than 1 in 20 under Granville
    double meanP = std::nan("");   // about 0.5 when Granville describes the tickets
    QString error;
};

// The share of simulated tickets whose largest gap reaches g.
inline double shareAtLeast(const lengths::Law& law, double g, double gaps)
{
    if (law.empty() || !(gaps > 0)) return std::nan("");
    const double t = law.atLeast(int(std::lround(g)));
    if (!(t > 0)) return 0;
    if (t >= 1) return 1;
    return -std::expm1(gaps * std::log1p(-t));
}

inline Result analyse(std::vector<Ticket> tickets, double lnX, double width)
{
    Result r;
    r.lnX = lnX;
    r.width = width;
    tickets.erase(std::remove_if(tickets.begin(), tickets.end(), [](const Ticket& t) { return !(t.gap > 0); }), tickets.end());
    r.tickets = int(tickets.size());
    if (tickets.empty()) {
        r.error = QStringLiteral("No range with a known largest gap yet.");
        return r;
    }
    if (!(lnX > 1) || !(width > lnX)) {
        r.error = QStringLiteral("The height or the size of the ranges is unknown: nothing to rank against.");
        return r;
    }
    r.gapsPerTicket = width / lnX;
    double top = 0;
    for (const auto& t : tickets) top = std::max(top, t.gap);
    // Well beyond the largest gap: a law cut just after it forgot every longer gap and made the records look ten times
    // rarer than they are (1 Jan 2027). Same reach as Gap lengths.
    const int max = std::clamp(int(top) + 40 * int(std::ceil(lnX)), 64, lengths::MaxLength);
    const auto cramer = lengths::cramerLaw(lnX, max), granville = lengths::granvilleLaw(lnX, max);
    std::vector<Ranked> ranked;
    double sum = 0;
    for (const auto& t : tickets) {
        Ranked k{t, shareAtLeast(cramer, t.gap, r.gapsPerTicket), shareAtLeast(granville, t.gap, r.gapsPerTicket)};
        if (std::isfinite(k.pGranville)) {
            sum += k.pGranville;
            r.beyond20 += k.pGranville < 0.05;
        }
        ranked.push_back(std::move(k));
    }
    r.meanP = sum / double(ranked.size());
    r.largest = *std::max_element(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) { return a.ticket.gap < b.ticket.gap; });
    auto unusual = ranked;
    std::stable_sort(unusual.begin(), unusual.end(), [](const Ranked& a, const Ranked& b) { return a.pGranville < b.pGranville; });
    if (unusual.size() > std::size_t(Records)) unusual.resize(std::size_t(Records));
    r.unusual = unusual;
    auto byMerit = ranked;
    std::stable_sort(byMerit.begin(), byMerit.end(), [](const Ranked& a, const Ranked& b) { return a.ticket.merit > b.ticket.merit; });
    if (byMerit.size() > std::size_t(Records)) byMerit.resize(std::size_t(Records));
    r.byMerit = byMerit;
    const double best = r.unusual.front().pGranville;
    if (std::isfinite(best)) {
        r.bestOfAll = -std::expm1(double(ranked.size()) * std::log1p(-std::min(best, 1 - 1e-16)));
        r.bestSigmas = nulls::sigmasFromP(r.bestOfAll);
        r.bestZone = nulls::zoneName(nulls::zone(r.bestSigmas));
    }
    return r;
}

}  // namespace pgn::science::glance
