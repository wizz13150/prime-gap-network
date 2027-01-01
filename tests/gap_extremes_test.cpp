#include "science/gap_extremes.h"
#include "science/gap_extremes_json.h"
#include "science/published_gaps_json.h"

#include <QCoreApplication>
#include <QElapsedTimer>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace pgn::science;
using namespace pgn::science::extremes;

namespace {
void require(bool ok, const std::string& why)
{
    if (!ok) throw std::runtime_error(why);
}
bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }
std::string show(double v) { return std::to_string(v); }

// Block maxima of a GEV(mu, sigma, xi): the count above the maximum is Exp(1).
std::vector<Ticket> gevMaxima(int n, double mu, double sigma, double xi, std::uint64_t seed)
{
    Rng rng(seed);
    std::vector<Ticket> tickets(n);
    for (auto& t : tickets) {
        const double e = rng.exponential();
        t.gaps = {xi == 0 ? mu - sigma * std::log(e) : mu + sigma * (std::pow(e, -xi) - 1) / xi};
    }
    return tickets;
}

// The r largest points of a Gumbel point process per ticket: counts above them are Gamma(k) partial sums.
std::vector<Ticket> gumbelTops(int n, int r, double mu, double sigma, std::uint64_t seed, double floor = NaN)
{
    Rng rng(seed);
    std::vector<Ticket> tickets(n);
    for (int i = 0; i < n; ++i) {
        double gamma = 0;
        for (int k = 0; k < r; ++k) {
            gamma += rng.exponential();
            const double z = mu - sigma * std::log(gamma);
            if (std::isfinite(floor) && z <= floor) break;
            tickets[i].gaps.push_back(z);
        }
        tickets[i].floor = floor;
        tickets[i].order = i;
    }
    return tickets;
}
}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        // Seeded generator: the same numbers for the same seed.
        {
            Rng a(7), b(7), c(8);
            const auto x = a.next();
            require(x == b.next() && x != c.next(), "The generator is not reproducible from its seed");
            Rng u(1);
            double sum = 0;
            for (int i = 0; i < 100000; ++i) sum += u.exponential();
            require(near(sum / 100000, 1, 0.01), "Exponential draws do not have mean 1: " + show(sum / 100000));
        }

        // Cramer's prediction at PGN's height: scale ln x, location ln x * ln(width / ln x).
        const double lnX = std::log(1.5e20), width = 2.5e14;
        const auto c = cramer(lnX, width);
        require(near(c.scale, 46.457167, 1e-5), "Cramer scale at 1.5e20: " + show(c.scale));
        require(near(c.location, 1361.8431, 1e-3), "Cramer location at 1.5e20 for 2.5e14 integers: " + show(c.location));
        require(near(cramerTail(lnX, width, 900, 1900).quantile(1), c.location, 1e-6), "The Cramer tail and its Gumbel disagree");
        require(!std::isfinite(cramer(0.5, 10).location), "A prediction was made for an impossible height");

        // Sigma scale: a 95 % interval of half-width 1.96 is one standard error.
        require(near(deviationSigmas({10, 10 - 1.959963984540054, 10 + 1.959963984540054}, 7), 3, 1e-9),
                "Observed minus expected in sigmas is wrong");
        require(!std::isfinite(deviationSigmas({10, NaN, NaN}, 7)), "A sigma was given without an interval");

        // Gumbel, r = 1: 2000 maxima of Gumbel(1250, 42).
        {
            const auto fit = fitGumbel(sample(gevMaxima(2000, 1250, 42, 0, 11), 1));
            require(fit.ok && near(fit.location.value, 1250, 3) && near(fit.scale.value, 42, 2.5),
                    "Gumbel fit missed (1250, 42): " + show(fit.location.value) + ", " + show(fit.scale.value));
            require(fit.location.low < 1250 && fit.location.high > 1250 && fit.scale.low < 42 && fit.scale.high > 42,
                    "The Gumbel 95 % intervals miss the true values");
            require(fit.location.high - fit.location.low < 8, "The Gumbel location interval is implausibly wide");
        }

        // Selected tickets (the chain shows only tickets whose largest gap reached the Gold target): read as random
        // blocks they bias the fit; conditioned on the selection they give the law back.
        {
            const double mu = 1250, sigma = 42, t = mu + sigma * std::log(1 / 0.33);
            std::vector<Ticket> kept, plain;
            for (auto& ticket : gevMaxima(9000, mu, sigma, 0, 41))
                if (ticket.gaps.front() >= t) {
                    plain.push_back(ticket);
                    ticket.selected = t;
                    kept.push_back(ticket);
                }
            require(kept.size() > 600, "Too few selected tickets: " + std::to_string(kept.size()));
            const auto naive = fitGumbel(sample(plain, 1)), fair = fitGumbel(sample(kept, 1));
            require(naive.ok && naive.scale.value < 0.8 * sigma && naive.location.value > mu + sigma,
                    "The unconditioned fit of selected tickets was expected to be biased: " + show(naive.location.value) + ", " +
                        show(naive.scale.value));
            // Within three standard errors (a truncated sample leaves the location loosely tied); the plain fit is far off.
            const auto within = [](const Estimate& e, double v) { return std::abs(e.value - v) < 3 * (e.high - e.low) / (2 * 1.959963984540054); };
            require(fair.ok && within(fair.location, mu) && within(fair.scale, sigma) && naive.location.low > mu + sigma,
                    "The conditioned fit missed (1250, 42): " + show(fair.location.value) + " [" + show(fair.location.low) + ", " + show(fair.location.high) + "], " + show(fair.scale.value) + " [" + show(fair.scale.low) + ", " + show(fair.scale.high) + "] naive " + show(naive.location.low));
            std::vector<double> thresholds(kept.size(), t);
            const auto nulls = simulateSelectedMaxima(cramerTail(std::log(1.5e20), 2.5e14, 900, 1900), thresholds, 5);
            require(nulls.size() == kept.size() && nulls.front() >= t - 2, "Selected null maxima fall below the selection");
            const auto positions = selectedReducedVariates(thresholds, fair.location.value, fair.scale.value);
            std::vector<double> sorted;
            for (const auto& k : kept) sorted.push_back(k.gaps.front());
            std::sort(sorted.begin(), sorted.end());
            const std::size_t mid = sorted.size() / 2;
            require(near(fair.location.value + fair.scale.value * positions[mid], sorted[mid], 6),
                    "Selected plotting positions do not put the median on the fitted line");
        }

        // GEV with a heavy and a bounded tail.
        for (const double xi : {0.2, -0.2}) {
            const auto fit = fitGev(sample(gevMaxima(3000, 100, 10, xi, 23), 1));
            require(fit.ok && near(fit.shape.value, xi, 0.06) && near(fit.location.value, 100, 1) && near(fit.scale.value, 10, 0.6),
                    "GEV fit missed xi = " + show(xi) + ": " + show(fit.location.value) + ", " + show(fit.scale.value) + ", " +
                        show(fit.shape.value));
            require(fit.shape.low < xi && fit.shape.high > xi, "The GEV shape interval misses " + show(xi));
        }
        {
            const auto fit = fitGev(sample(gevMaxima(3000, 100, 10, 0, 29), 1));
            require(fit.shape.low < 0 && fit.shape.high > 0, "The GEV shape interval excludes 0 on Gumbel data");
        }

        // r-largest: more order statistics per ticket, tighter estimates of the same law.
        {
            const auto tops = gumbelTops(400, 20, 1240, 43, 31);
            const auto one = fitGumbel(sample(tops, 1)), twenty = fitGumbel(sample(tops, 20));
            require(near(twenty.location.value, 1240, 2) && near(twenty.scale.value, 43, 1),
                    "r-largest fit missed (1240, 43): " + show(twenty.location.value) + ", " + show(twenty.scale.value));
            require(twenty.scale.high - twenty.scale.low < (one.scale.high - one.scale.low) / 2,
                    "Twenty order statistics did not narrow the scale interval");
            require(twenty.gaps == 8000 && twenty.shortTickets == 0, "The r-largest sample did not use 20 gaps per ticket");
        }

        // A list complete above a publication floor: tickets with fewer gaps still count.
        {
            const double floor = 1240 - 43;  // about e = 2.7 gaps above it per ticket
            const auto published = gumbelTops(600, 200, 1240, 43, 37, floor);
            const auto s = sample(published, 100);
            require(s.shortTickets > 500, "The floor did not shorten the published lists");
            const auto fit = fitGumbel(s);
            require(near(fit.location.value, 1240, 4) && near(fit.scale.value, 43, 3),
                    "Floor-censored fit missed (1240, 43): " + show(fit.location.value) + ", " + show(fit.scale.value));
            auto naive = published;
            for (auto& t : naive) t.floor = NaN;  // the same gaps, wrongly read as top-k lists
            require(!near(fitGumbel(sample(naive, 100)).scale.value, 43, 3), "Ignoring the floor should bias the fit");
        }

        // Bootstrap band: reproducible from its seed, and it holds the fitted line.
        {
            const auto tickets = gevMaxima(300, 1250, 42, 0, 41);
            std::vector<double> maxima;
            for (const auto& t : tickets) maxima.push_back(t.gaps[0]);
            std::sort(maxima.begin(), maxima.end());
            const auto y = reducedVariates(maxima.size());
            const auto a = bootstrap(maxima, y, 100, 5, true), b = bootstrap(maxima, y, 100, 5, true), d = bootstrap(maxima, y, 100, 6, true);
            require(a.low == b.low && a.high == b.high && a.shape.low == b.shape.low, "The bootstrap band is not reproducible");
            require(a.low != d.low, "Another seed gave the same bootstrap band");
            const auto fit = fitGumbel(sample(tickets, 1));
            const auto mid = y.size() / 2;
            const double line = fit.location.value + fit.scale.value * y[mid];
            require(a.resamples == 100 && a.low[mid] < line && line < a.high[mid], "The band does not hold the fitted line");
            require(a.shape.low < 0 && a.shape.high > 0, "The bootstrap shape interval excludes 0 on Gumbel data");
        }

        // Granville's sieve model: exact at h = 2, lighter tail than Cramer at PGN's height.
        {
            const auto g = granville(lnX, width, 2, 1900, 3000, 99);
            require(g.sieveLimit == 43 && near(g.rho, 0.15189, 1e-4), "Granville sieve parameters: " + show(g.rho));
            require(near(g.tail.logCount.front(), std::log(width / lnX), 1e-12), "Every prime has a gap of at least 2");
            for (std::size_t i = 1; i < g.tail.logCount.size(); ++i)
                require(g.tail.logCount[i] <= g.tail.logCount[i - 1], "The Granville tail increases");
            const auto local = localGumbel(g.tail, lnX);
            require(local.location > 1220 && local.location < 1310 && local.scale > 40 && local.scale < 47,
                    "Granville model at 1.5e20: " + show(local.location) + ", " + show(local.scale));
            const auto again = granville(lnX, width, 2, 1900, 3000, 99);
            require(again.tail.logCount == g.tail.logCount, "The Granville tail is not reproducible from its seed");
        }

        // Simulated Cramer maxima: mean mu + gamma sigma, reproducible.
        {
            const auto tail = cramerTail(lnX, width, 900, 1900);
            const auto sims = simulateMaxima(tail, 4000, 3);
            double mean = 0;
            for (const double m : sims) mean += m;
            mean /= double(sims.size());
            require(near(mean, c.location + 0.5772156649 * c.scale, 3), "Simulated Cramer maxima have mean " + show(mean));
            require(sims == simulateMaxima(tail, 4000, 3), "Null simulations are not reproducible");
        }

        // Too few tickets: say so, fit nothing.
        {
            Options options;
            options.lnX = lnX;
            options.width = width;
            options.nullSamples = 500;
            options.resamples = 20;
            require(analyse({}, options).status == Analysis::Status::Empty, "No ticket must give an empty analysis");
            const auto few = analyse(gevMaxima(MinFitTickets - 1, 1250, 42, 0, 3), options);
            require(few.status == Analysis::Status::TooFew && few.ranks.empty() && few.band.low.empty(),
                    "A fit was made on too few tickets");
            require(few.maxima.size() == std::size_t(MinFitTickets - 1) && few.nullCramer.size() == few.maxima.size(),
                    "The few tickets were not kept for display");
            const auto enough = analyse(gevMaxima(MinFitTickets, 1250, 42, 0, 3), options);
            require(enough.status == Analysis::Status::Ready && enough.ranks.size() == 4 && !enough.ranks[0].gev.ok,
                    "Twenty tickets must give a Gumbel fit but no shape");
            const auto packet = extremesPacket("chain", ExtremeInput{}, few);
            require(packet.value("status") == "too_few" && packet.value("ranks").toArray().isEmpty() && !packet.contains("band"),
                    "The too-few packet carries a fit");
        }

        // Published gaps grouped on the chain's ticket grid.
        {
            PublishedGapSnapshot snap;
            snap.height = 100;
            snap.goldBlocks = 3;
            const auto gap = [](int height, const char* lower, quint64 g) {
                PublishedGap p;
                p.height = height;
                p.lower = QString::fromLatin1(lower);
                p.gap = g;
                return p;
            };
            snap.gaps = {gap(10, "150000000000000000101", 1300), gap(12, "150000000000000000901", 1150),
                         gap(12, "150000000000000000901", 1150),  // published twice
                         gap(20, "150000250000000000003", 1260), gap(95, "150000500000000000007", 1400)};
            const auto in = chainExtremeInput(snap, "150000000000000000000", "250000000000000",
                                              {"150000000000000000000", "150000250000000000000", "150000750000000000000"});
            require(in.error.isEmpty() && in.tickets.size() == 2, "Published gaps were not grouped into two settled tickets");
            require(in.tickets[0].gaps == std::vector<double>{1300, 1150} && in.tickets[0].order == 10 && in.tickets[0].floor == 1149,
                    "The first ticket's list is wrong");
            require(in.counts.value("recent_excluded").toInt() == 1 && in.counts.value("revealed_without_gaps").toInt() == 1 &&
                        in.counts.value("tickets_with_gaps").toInt() == 3 && in.counts.value("publication_floor").toInteger() == 1150,
                    "The chain counters are wrong");
            {
                // Each ticket has the floor of its own start: the highest target of the blocks before its gaps, minus 3.
                auto told = snap;
                told.gaps = {gap(210, "150000000000000000101", 1300), gap(212, "150000000000000000901", 1210),
                             gap(450, "150000250000000000003", 1260)};
                told.height = 500;
                told.targetsQ16 = QVector<int>(500, 27 * 65536);
                told.targetsQ16[199] = 29 * 65536;  // block 200: before the first ticket's gaps, too old for the second's
                const auto own = chainExtremeInput(told, "150000000000000000000", "250000000000000", {});
                const double ln = std::log(1.5e20);
                require(own.tickets.size() == 2 && near(own.tickets[0].floor, 26 * ln, 1.01) && near(own.tickets[1].floor, 24 * ln, 1.01),
                        "A ticket is not read above the floor of its own start");
                require(own.counts.value("publication_floor").toInteger() == qint64(own.tickets[1].floor) + 1 &&
                            own.counts.value("publication_floor_high").toInteger() == qint64(own.tickets[0].floor) + 1,
                        "The floors shown are not those of the tickets");
            }
            require(near(in.lnX, std::log(1.5e20), 1e-5) && in.width == 2.5e14, "The chain height or ticket width is wrong");
            require(!chainExtremeInput(snap, "", "250000000000000", {}).error.isEmpty(), "A missing ticket grid was guessed");

            // What one person published: the gaps of their ranges, and the Gold of a block of theirs whose range is not known
            // yet. The near misses of others in that block, and the Golds of others, are not theirs.
            for (auto& g : snap.gaps) g.kind = g.height == 12 ? PublishedGap::Kind::NearMiss : PublishedGap::Kind::Gold;
            snap.gaps.append(gap(95, "150000250000000000901", 1180));
            snap.gaps.last().kind = PublishedGap::Kind::NearMiss;
            const auto mine = publishedBy(snap, "150000000000000000000", "250000000000000", {"1"}, {95});
            require(mine.gaps.size() == 4 && mine.gaps.last().gap == 1400 && mine.height == snap.height, "The gaps of one person are not those of their ranges and Golds");
            require(publishedBy(snap, "150000000000000000000", "250000000000000", {}, {}).gaps.isEmpty(), "Nobody's gaps were given to someone");
            const auto all = chainExtremeInput(mine, "150000000000000000000", "250000000000000", {}, 0);
            require(all.tickets.size() == 2 && all.tickets[1].gaps == std::vector<double>{1400}, "A record of the last blocks is not counted at once");
        }

        // Own reports: plain top-100 lists, labelled.
        {
            OwnReportScan scan;
            OwnReport r;
            r.start = "150000000000000000000";
            r.positions = "250000000000000";
            r.best = {{"150000000000000000101", "150000000000000001321", 1220}, {"150000000000000000301", "150000000000000001341", 1040}};
            scan.reports = {r};
            const auto in = ownExtremeInput(scan);
            require(in.tickets.size() == 1 && in.tickets[0].gaps.front() == 1220 && !std::isfinite(in.tickets[0].floor),
                    "An own report was not read as a top-k list");
            scan.hidden = true;
            require(!ownExtremeInput(scan).error.isEmpty(), "Hidden own reports were analysed");
            const auto packet = extremesFor("own", in);
            require(packet.value("label") == OwnReportLabel && packet.value("status") == "too_few", "The own packet is not labelled");
        }

        // A full analysis at PGN's scale, timed: it runs on a worker thread in Horizon.
        {
            ExtremeInput in;
            in.lnX = lnX;
            in.width = width;
            in.tickets = gumbelTops(500, 100, 1234, 41, 53);
            QElapsedTimer timer;
            timer.start();
            const auto packet = extremesFor("own", in);
            const auto ms = timer.elapsed();
            const auto ranks = packet.value("ranks").toArray();
            require(packet.value("status") == "ready" && ranks.size() == 4 && packet.value("maxima").toArray().size() == 500,
                    "The full analysis packet is incomplete");
            const auto r20 = ranks[2].toObject().value("gumbel").toObject();
            require(near(r20.value("location").toArray()[0].toDouble(), 1234, 3), "The packet does not carry the r = 20 fit");
            // 500 tickets: groups of ceil(500 / 8) = 63, so 7 groups, the last one holding the rest.
            const auto windows = ranks[0].toObject().value("windows").toArray();
            require(windows.size() == 7 && windows[6].toObject().value("tickets").toInt() == 500 - 6 * 63,
                    "Seven groups of tickets were expected");
            require(packet.value("band").toObject().value("low").toArray().size() == 500, "The band was not sent");
            // Null models in the shape the tab's shared null-model selector will use, and the sigma scale.
            const auto nulls = packet.value("nulls").toArray();
            require(nulls.size() == 2 && nulls[0].toObject().value("key") == "cramer" && nulls[1].toObject().value("key") == "granville" &&
                        nulls[0].toObject().value("simulated").toArray().size() == 500 && nulls[1].toObject().value("line").toArray().size() == 500,
                    "The null models were not sent");
            const auto z = r20.value("sigmas").toObject().value("cramer").toObject().value("location").toDouble();
            require(z < -20, "Data 128 below Cramer's location must sit far below it in sigmas: " + show(z));
            const auto bytes = QJsonDocument(packet).toJson(QJsonDocument::Compact).size();
            require(bytes < 200 * 1024, "The packet is too large for the bridge: " + std::to_string(bytes));
            std::cout << "full analysis of 500 tickets x 100 gaps: " << ms << " ms, " << bytes << " bytes\n";
        }
    } catch (const std::exception& failure) {
        std::cerr << "FAIL gap extremes: " << failure.what() << "\n";
        return 1;
    }
    std::cout << "PASS gap extremes: Gumbel, GEV and r-largest fits recover known laws; Cramer and Granville null models; "
                 "seeded bootstrap; too few tickets fit nothing\n";
    return 0;
}
