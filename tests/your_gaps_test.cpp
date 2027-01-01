// Number Lens, "Your gaps at a glance" (science/your_gaps.h): the share of simulated tickets doing at least as well,
// the records, the best of many tickets, real primes where Granville should rank the tickets fairly.
#include "science/your_gaps.h"
#include "science/your_gaps_json.h"

#include <QFile>
#include <QJsonDocument>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace pgn::science;
namespace yg = pgn::science::glance;

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL your gaps: %s (after %d checks)\n", why, checks);
        std::exit(1);
    }
}

// Real primes: the largest gap of each block of 20 000 between 1 000 000 and 3 000 000.
std::vector<yg::Ticket> realTickets(double& lnSum)
{
    const int limit = 3000000, width = 20000;
    std::vector<char> composite(limit + 200, 0);
    for (int i = 2; i * i < int(composite.size()); ++i)
        if (!composite[i])
            for (int j = i * i; j < int(composite.size()); j += i) composite[j] = 1;
    std::vector<yg::Ticket> out;
    lnSum = 0;
    for (int start = 1000000; start < limit; start += width) {
        int p = start, best = 0, lower = 0;
        while (composite[p]) ++p;
        while (p < start + width) {
            int q = p + 1;
            while (composite[q]) ++q;
            if (q - p > best) {
                best = q - p;
                lower = p;
            }
            p = q;
        }
        lnSum += std::log(double(lower));
        out.push_back({double(best), QString::number(lower), best / std::log(double(lower)), double(start)});
    }
    return out;
}
}  // namespace

int main(int argc, char** argv)
{
    // The share of simulated tickets doing at least as well.
    const double L = std::log(2e6);
    const auto cramer = lengths::cramerLaw(L, 400);
    need(std::abs(yg::shareAtLeast(cramer, 1, 1000) - 1) < 1e-12, "every ticket reaches a gap of 1");
    need(yg::shareAtLeast(cramer, 60, 1000) > yg::shareAtLeast(cramer, 120, 1000), "larger gaps are rarer");
    need(yg::shareAtLeast(cramer, 120, 2000) > yg::shareAtLeast(cramer, 120, 1000), "bigger tickets reach further");
    // One gap: the share is the tail itself.
    need(std::abs(yg::shareAtLeast(cramer, 40, 1) - cramer.atLeast(40)) < 1e-15, "one gap per ticket: the tail");

    // A record is as rare as the whole tail says, gaps longer than it included: for Cramer, gaps * (1 - 1/L)^(g - 1).
    {
        const double height = 46.45, width = 2.5e14;
        const auto one = yg::analyse({{1518, "149214453635317533613", 32.68, 1}, {1250, "149000000000000000003", 26.9, 2}}, height, width);
        for (const auto& k : one.byMerit) {
            const double count = width / height * std::pow(1 - 1 / height, k.ticket.gap - 1);
            need(std::abs(k.pCramer / -std::expm1(-count) - 1) < 1e-6, "the rarity of a record counts the longer gaps too");
            need(k.pGranville > 0 && k.pGranville < k.pCramer, "Granville: rarer than Cramer, never cut");
        }
    }

    // Edge cases.
    need(yg::analyse({}, L, 20000).error.contains("No range"), "empty");
    need(yg::analyse({{60, "1000003", 4.3, 1}}, std::nan(""), 20000).error.contains("unknown"), "no height, no ranking");
    const auto one = yg::analyse({{60, "1000003", 4.3, 1}}, L, 20000);
    need(one.error.isEmpty() && one.unusual.size() == 1 && std::abs(one.bestOfAll - one.unusual[0].pGranville) < 1e-12, "one ticket: best of one");

    // Real primes.
    double lnSum = 0;
    const auto real = realTickets(lnSum);
    const auto r = yg::analyse(real, lnSum / double(real.size()), 20000);
    need(r.error.isEmpty() && r.tickets == 100 && r.unusual.size() == std::size_t(yg::Records) && r.byMerit.size() == std::size_t(yg::Records), "100 real tickets");
    need(std::abs(r.gapsPerTicket - 20000 / r.lnX) < 1e-9, "about width / ln x gaps per ticket");
    for (std::size_t i = 1; i < r.unusual.size(); ++i) need(r.unusual[i - 1].pGranville <= r.unusual[i].pGranville, "most unusual first");
    for (std::size_t i = 1; i < r.byMerit.size(); ++i) need(r.byMerit[i - 1].ticket.merit >= r.byMerit[i].ticket.merit, "highest merit first");
    double top = 0;
    for (const auto& t : real) top = std::max(top, t.gap);
    need(r.largest.ticket.gap == top && !r.largest.ticket.lower.isEmpty(), "the largest gap of all");
    std::printf("real: mean p %.3f  rarer than 1 in 20: %d  most unusual: gap %.0f at %s, 1 in %.0f (Granville), 1 in %.0f (Cramer)  best of 100: %.3f (%+.2f sigma %s)\n",
                r.meanP, r.beyond20, r.unusual[0].ticket.gap, qPrintable(r.unusual[0].ticket.lower), 1 / r.unusual[0].pGranville,
                1 / r.unusual[0].pCramer, r.bestOfAll, r.bestSigmas, r.bestZone);
    // The most unusual ticket is the maximal gap of 148 after 2 010 733, a record among all primes.
    need(r.unusual[0].ticket.lower == "2010733" && r.unusual[0].ticket.gap == 148 && r.largest.ticket.lower == "2010733", "the record gap of 148 stands out");
    need(r.unusual[0].pGranville > 0 && r.unusual[0].pGranville < 0.01, "about 1 in 150 tickets");
    need(r.meanP > 0.3 && r.meanP < 0.7, "Granville ranks real tickets fairly: mean share near one half");
    need(r.beyond20 <= 15, "few real tickets rarer than 1 in 20");
    need(r.bestOfAll > 0.001 && std::abs(r.bestSigmas) < 3.5, "the best of 100 real tickets is not surprising");

    // The packet.
    ExtremeInput input;
    input.lnX = r.lnX;
    input.width = 20000;
    input.orderLabel = "Position on the number line";
    for (const auto& t : real) {
        input.tickets.push_back({{t.gap}, std::nan(""), t.order});
        input.topMerits.push_back(t.merit);
        input.topLowers.push_back(t.lower);
    }
    const auto packet = glanceFor("own", input);
    if (argc == 3 && std::string(argv[1]) == "--json") {  // for looking at the page with real primes
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(glanceFor("chain", input)).toJson(QJsonDocument::Compact));
    }
    need(packet.value("status") == "ready" && packet.value("label") == OwnReportLabel && packet.value("unusual").toArray().size() == yg::Records, "packet");
    need(packet.value("largest").toObject().value("lower").toString() == r.largest.ticket.lower, "packet largest");
    input.width = std::nan("");
    need(glanceFor("chain", input).value("status") == "unavailable", "packet without a ticket size");
    input.tickets.clear();
    need(glanceFor("chain", input).value("status") == "empty", "packet empty");
    input.error = "The chain did not state its ticket grid.";
    need(glanceFor("chain", input).value("status") == "unavailable", "packet unavailable");

    std::printf("PASS your gaps: %d checks\n", checks);
    return 0;
}
