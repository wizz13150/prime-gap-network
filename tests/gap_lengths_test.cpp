// Number Lens, "Gap length histogram" (science/gap_lengths.h): the laws, the empty and short cases, real primes.
#include "science/gap_lengths.h"
#include "science/gap_lengths_json.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <QFile>
#include <QJsonDocument>

using namespace pgn::science;

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL gap lengths: %s (after %d checks)\n", why, checks);
        std::exit(1);
    }
}

// The 10 largest gaps of each block of 20 000 integers between 1 000 000 and 2 000 000, from an exact sieve.
std::vector<extremes::Ticket> realTickets()
{
    const int limit = 2000000, width = 20000;
    std::vector<char> composite(limit + 200, 0);
    for (int i = 2; i * i < int(composite.size()); ++i)
        if (!composite[i])
            for (int j = i * i; j < int(composite.size()); j += i) composite[j] = 1;
    std::vector<extremes::Ticket> tickets;
    for (int start = 1000000; start < limit; start += width) {
        extremes::Ticket t;
        int p = start;
        while (composite[p]) ++p;
        while (p < start + width) {
            int q = p + 1;
            while (composite[q]) ++q;
            t.gaps.push_back(q - p);
            p = q;
        }
        std::sort(t.gaps.begin(), t.gaps.end(), std::greater<>());
        t.gaps.resize(10);
        t.order = start;
        tickets.push_back(t);
    }
    return tickets;
}
}  // namespace

int main(int argc, char** argv)
{
    // The laws.
    const auto cramer = lengths::cramerLaw(14, 2000);
    need(std::abs(cramer.tail[1] - 1) < 1e-6, "Cramer sums to one");
    need(cramer.p[3] > 0, "Cramer has odd gaps");
    const auto granville = lengths::granvilleLaw(14, 2000, 2000, 7);
    need(std::abs(granville.tail[1] - 1) < 0.02, "Granville sums to one");
    double odd = 0;
    for (int h = 3; h < 2000; h += 2) odd += granville.p[std::size_t(h)];
    need(odd == 0, "Granville never gives an odd gap after the sieve by 2");
    need(granville.p[6] > granville.p[4] && granville.p[12] > granville.p[10], "Granville favours multiples of 6");

    // Empty and short.
    need(!lengths::analyse({}, 14).error.isEmpty(), "no ticket");
    extremes::Ticket few;
    few.gaps = {40, 30, 20};
    need(lengths::analyse({few}, 14).error.contains("at least 30"), "too few");
    need(!lengths::analyse(realTickets(), 1).error.isEmpty(), "unknown height");

    // Real primes between one and two million.
    const auto tickets = realTickets();
    const auto r = lengths::analyse(tickets, std::log(1.5e6), 199);
    std::printf("gaps %d  six %.3f granville %.3f cramer %.3f  odd(cramer) %.3f  excess %.2f granville %.2f cramer %.2f  "
                "six sigmas %.2f  excess sigmas %.2f  bins %zu\n",
                r.gaps, r.sixShare, r.sixGranville, r.sixCramer, r.oddCramer, r.excess, r.excessGranville, r.excessCramer,
                r.six.sigmas, r.meanExcess.sigmas, r.bins.size());
    // At most nine free gaps per ticket: the tenth is the level, and gaps tied with it are not free either.
    need(r.error.isEmpty() && r.gaps <= 50 * 9 && r.gaps > 50 * 6, "free gaps above each ticket's level");
    need(r.oddCramer > 0.4, "Cramer expects odd gaps");
    need(r.sixShare > r.sixCramer + 0.1, "real gaps favour multiples of 6, against Cramer");
    need(std::abs(r.six.sigmas) < 3.5, "Granville is not surprised by the multiples of 6");
    need(r.six.worlds == 199 && std::isfinite(r.six.low) && r.six.low <= r.six.high, "the band");
    int observed = 0;
    double expected = 0;
    {
        // A gap far beyond the others stands in the bar of its own length, not in the last bar that fits.
        auto far = tickets;
        far.front().gaps.front() = 1666;
        const auto wide = lengths::analyse(far, std::log(1500000.0), 19);
        bool own = false;
        for (const auto& b : wide.bins) own = own || (b.from <= 1666 && 1666 < b.to && b.observed == 1);
        need(own && wide.bins.size() > 80, "the longest gap is not in its own bar");
    }
    for (const auto& b : r.bins) {
        observed += b.observed;
        expected += b.granville;
        need(b.low <= b.high, "each bin has a band");
    }
    need(observed == r.gaps && std::abs(expected - r.gaps) < 0.02 * r.gaps, "the histogram holds every gap, and so does Granville");
    // By residue mod 6: real gaps are all even; Granville sees it, Cramer does not.
    need(r.residue[1] + r.residue[3] + r.residue[5] == 0 && r.residueGranville[1] + r.residueGranville[3] + r.residueGranville[5] < 1e-12,
         "no odd gap, and Granville knows it");
    need(std::abs(r.residueCramer[1] + r.residueCramer[3] + r.residueCramer[5] - r.oddCramer) < 1e-9, "Cramer's odd gaps, by residue");
    need(std::abs(r.residue[0] - r.sixShare) < 1e-12 && std::abs(r.residueGranville[0] - r.sixGranville) < 1e-9, "residue 0 is the share of 6");
    double total = 0;
    for (const double s : r.residue) total += s;
    need(std::abs(total - 1) < 1e-9, "the residues hold every gap");
    // The data for the page (the same input as Extremes per ticket).
    const auto again = lengths::analyse(tickets, std::log(1.5e6), 199);
    need(again.six.p == r.six.p && again.meanExcess.sigmas == r.meanExcess.sigmas, "same seed, same worlds");
    ExtremeInput input;
    input.tickets = tickets;
    input.lnX = std::log(1.5e6);
    const auto packet = lengthsFor("own", input, 39);
    if (argc == 3 && std::string(argv[1]) == "--json") {  // the packet, for looking at the page with real primes
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(lengthsFor("chain", input)).toJson(QJsonDocument::Compact));
    }
    need(packet.value("channel") == "lengths" && packet.value("status") == "ready" && packet.value("label") == OwnReportLabel, "packet");
    need(packet.value("residues").toArray().size() == 6 && packet.value("bins").toArray().size() == int(r.bins.size()), "packet arrays");
    need(packet.value("six").toObject().value("granville").toDouble() > 0.4, "packet six");
    input.error = "The chain did not state its ticket grid.";
    need(lengthsFor("chain", input).value("status") == "unavailable", "packet unavailable");
    input.error.clear();
    input.tickets.resize(2);
    need(lengthsFor("chain", input).value("status") == "too_few", "packet too few");
    std::printf("PASS gap lengths: %d checks\n", checks);
    return 0;
}
