// Number Lens, "Gap length histogram" (science/gap_lengths.h): the laws, the empty and short cases, real primes.
#include "science/gap_lengths.h"

#include <cstdio>
#include <cstdlib>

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

int main()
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
    for (const auto& b : r.bins) {
        observed += b.observed;
        expected += b.granville;
        need(b.low <= b.high, "each bin has a band");
    }
    need(observed == r.gaps && std::abs(expected - r.gaps) < 0.02 * r.gaps, "the histogram holds every gap, and so does Granville");
    const auto again = lengths::analyse(tickets, std::log(1.5e6), 199);
    need(again.six.p == r.six.p && again.meanExcess.sigmas == r.meanExcess.sigmas, "same seed, same worlds");
    std::printf("PASS gap lengths: %d checks\n", checks);
    return 0;
}
