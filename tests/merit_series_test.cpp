// Number Lens, "Merit over your tickets" (science/merit_series.h): the statistics on known series, a drift and a
// streak that the shuffled order cannot produce, real primes where the order should not matter, the edge cases.
#include "science/merit_series.h"
#include "science/merit_series_json.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace pgn::science;
namespace ms = pgn::science::merits;

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL merit series: %s (after %d checks)\n", why, checks);
        std::exit(1);
    }
}

using Tickets = std::vector<std::pair<double, double>>;

// Real primes: the largest gap of each block of 20 000 between 1 000 000 and 3 000 000, its merit, by position.
Tickets realTickets()
{
    const int limit = 3000000, width = 20000;
    std::vector<char> composite(limit + 200, 0);
    for (int i = 2; i * i < int(composite.size()); ++i)
        if (!composite[i])
            for (int j = i * i; j < int(composite.size()); j += i) composite[j] = 1;
    Tickets out;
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
        out.emplace_back(start, best / std::log(double(lower)));
    }
    return out;
}

Tickets noise(int n, std::uint64_t seed)
{
    extremes::Rng rng(seed);
    Tickets out;
    for (int i = 0; i < n; ++i) out.emplace_back(i, 10 + 3 * rng.uniform());
    return out;
}
}  // namespace

int main(int argc, char** argv)
{
    // The statistics on known series.
    std::vector<double> line(100);
    for (int i = 0; i < 100; ++i) line[std::size_t(i)] = i;
    need(std::abs(ms::slope(line) - 100) < 1e-9, "slope: +1 per ticket is +100 per 100 tickets");
    need(ms::bestWindow({1, 5, 2, 8, 9, 1}, 2) == 8.5 && std::isnan(ms::bestWindow({1, 2}, 3)), "best window");
    need(ms::rolling(line, 10).size() == 91 && ms::rolling(line, 10).front() == 4.5, "rolling mean");

    // Edge cases.
    need(ms::analyse({}).error.contains("No range"), "empty");
    const auto few = ms::analyse(noise(5, 1));
    need(few.error.contains("at least 20") && few.merit.size() == 5, "too few, points kept");
    const auto dirty = ms::analyse({{1, 2}, {2, std::nan("")}, {3, -1}});
    need(dirty.merit.size() == 1, "unreadable merits left out");

    // Noise: nothing to find.
    const auto calm = ms::analyse(noise(200, 7));
    need(calm.error.isEmpty() && calm.merit.size() == 200 && calm.window == 20, "200 tickets, window of 20");
    for (const auto& s : calm.stats) need(std::abs(s.c.sigmas) < 3.5 && s.c.worlds == 199, "noise looks like a shuffled order");
    need(calm.mean.size() == 181 && calm.low.size() == 181 && calm.high.size() == 181, "band beside every rolling mean");
    int inside = 0;
    for (std::size_t i = 0; i < calm.mean.size(); ++i) inside += calm.mean[i] >= calm.low[i] && calm.mean[i] <= calm.high[i];
    need(inside > 150, "noise stays mostly inside its band");

    // A drift, then a streak: what a shuffled order cannot make.
    auto drift = noise(200, 8);
    for (std::size_t i = 0; i < drift.size(); ++i) drift[i].second += 0.02 * double(i);
    const auto d = ms::analyse(drift);
    need(d.stats[0].c.atFloor && d.stats[0].c.sigmas > 2 && std::string(d.stats[0].key) == "slope", "a drift is beyond every shuffled order");
    auto streak = noise(200, 9);
    for (std::size_t i = 100; i < 120; ++i) streak[i].second += 4;
    const auto s = ms::analyse(streak);
    need(s.stats[3].c.atFloor && std::string(s.stats[3].key) == "window", "a lucky streak is beyond every shuffled order");
    need(ms::analyse(streak).stats[1].c.p == s.stats[1].c.p, "same seed, same worlds");

    // Real primes along the number line.
    const auto real = ms::analyse(realTickets());
    need(real.error.isEmpty() && real.merit.size() == 100, "100 real tickets");
    for (const auto& st : real.stats) {
        std::printf("real %-6s observed %8.4f  sigmas %+.2f  adjusted %+.2f %s\n", st.key, st.c.observed, st.c.sigmas, st.adjustedSigmas, st.adjustedZone);
        need(std::abs(st.c.sigmas) < 3.5, "real merits: the order along the line does not matter");
    }
    need(real.median > 3 && real.median < 8, "real merits of block maxima");

    // The packet.
    ExtremeInput input;
    input.orderLabel = "Position on the number line";
    for (const auto& [o, m] : realTickets()) {
        input.tickets.push_back({{m}, std::nan(""), o});
        input.topMerits.push_back(m);
        input.topLowers.push_back(QString::number(o, 'g', 17));  // a stand-in prime that names its point
    }
    const auto packet = meritsFor("own", input, 49);
    {
        const auto points = packet.value("points").toArray(), lowers = packet.value("lowers").toArray();
        bool same = lowers.size() == points.size();
        for (int i = 0; same && i < points.size(); ++i)
            same = lowers[i].toString() == QString::number(points[i].toArray()[0].toDouble(), 'g', 17);
        need(same, "each point carries the lower prime of its own gap");
        // Task NL (11 Dec 2026): each point also carries the exact length of that gap, or null when it is not an integer.
        const auto gaps = packet.value("gaps").toArray();
        bool nulls = gaps.size() == points.size();
        for (int i = 0; nulls && i < gaps.size(); ++i) nulls = gaps[i].isNull();
        need(nulls, "a gap that is not a whole number is never sent as a length");
        ExtremeInput whole = input;
        for (std::size_t i = 0; i < whole.tickets.size(); ++i) whole.tickets[i].gaps = {double(2 * (100 + i))};
        const auto wp = meritsFor("own", whole, 49);
        const auto wl = wp.value("lowers").toArray(), wg = wp.value("gaps").toArray();
        bool exact = wg.size() == wl.size() && wg.size() == 100;
        for (int i = 0; exact && i < wg.size(); ++i) {
            std::size_t k = 0;
            while (k < whole.topLowers.size() && whole.topLowers[k] != wl[i].toString()) ++k;
            exact = k < whole.tickets.size() && wg[i].toInteger() == qint64(2 * (100 + k));
        }
        need(exact, "each point carries the exact length of its own gap, in the order of the lower primes");
    }
    {   // The power of 2 chart (Robert, 30 Dec 2026): neighbours on the number line are combined, never neighbours in time.
        need(ms::bestOfPairs({1, 5, 4, 2, 9}) == std::vector<double>({5, 4}), "the higher merit of each pair, a lone last ticket left out");
        std::vector<double> v;
        for (const auto& t : noise(1600, 11)) v.push_back(t.second);
        const auto levels = ms::doublings(v);
        need(levels.size() == 5 && levels[0].tickets == 1 && levels[4].tickets == 16, "five lines: 1, 2, 4, 8 and 16 tickets");
        std::size_t in = 0, all = 0;
        for (std::size_t k = 0; k < levels.size(); ++k) {
            const auto& d = levels[k];
            need(d.best.size() == 1600u >> k && d.low.size() == d.mean.size() && d.high.size() == d.mean.size(), "one band beside every line");
            need(k == 0 || d.average > levels[k - 1].average, "more tickets, a higher best merit");
            for (std::size_t i = 0; i < d.mean.size(); ++i, ++all) in += d.mean[i] >= d.low[i] && d.mean[i] <= d.high[i];
        }
        need(double(in) > 0.8 * double(all), "noise stays mostly inside the five bands");
        need(ms::doublings(std::vector<double>(v.begin(), v.begin() + 40)).size() == 2, "a line needs 20 values");
        // Blocks may publish the high merits first: the packet follows the places, not the blocks.
        ExtremeInput late;
        late.orderLabel = "Block of first publication";
        for (int i = 0; i < 400; ++i) {
            late.tickets.push_back({{1000}, std::nan(""), v[i] > 5 ? 1.0 : 700.0});
            late.topMerits.push_back(v[i]);
            late.topLowers.push_back(QString::number(1000 + i));
            late.places.push_back(i + 1);
        }
        const auto p = meritsFor("chain", late, 49);
        const auto points = p.value("points").toArray();
        bool placed = points.size() == 400 && p.value("order_label") == "Ticket on the number line";
        for (int i = 0; placed && i < 400; ++i) placed = points[i].toArray()[0].toInt() == i + 1 && points[i].toArray()[1].toDouble() == v[i];
        need(placed, "every ticket at its place on the number line");
        const auto lines = p.value("doublings").toArray();
        need(lines.size() == 5 && lines[1].toObject().value("curve").toArray()[0].toArray().size() == 4, "the lines and bands reach the page");
    }
    if (argc == 3 && std::string(argv[1]) == "--json") {  // for looking at the page with real primes
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(meritsFor("chain", input)).toJson(QJsonDocument::Compact));
    }
    need(packet.value("status") == "ready" && packet.value("label") == OwnReportLabel && packet.value("points").toArray().size() == 100, "packet");
    need(packet.value("stats").toObject().keys().size() == 4 && packet.value("order_label") == "Position on the number line", "packet stats");
    input.tickets.resize(3);
    input.topMerits.resize(3);
    input.topLowers.resize(3);
    need(meritsFor("chain", input).value("lowers").toArray().size() == 3, "lowers with too few tickets");
    need(meritsFor("chain", input).value("status") == "too_few" && meritsFor("chain", input).value("points").toArray().size() == 3, "packet too few");
    input.error = "The chain did not state its ticket grid.";
    need(meritsFor("chain", input).value("status") == "unavailable", "packet unavailable");

    std::printf("PASS merit series: %d checks\n", checks);
    return 0;
}
