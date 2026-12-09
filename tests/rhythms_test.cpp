// Number Lens, rhythms along a ticket (science/rhythms.h): known spectra, an injected period and an injected memory
// that must be found, and real tickets from an exact sieve where nothing should be.
#include "science/rhythms.h"
#include "science/rhythms_json.h"

#include <QFile>
#include <QJsonDocument>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <numeric>
#include <string>

using namespace pgn::science;
namespace rh = pgn::science::rhythms;

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL rhythms: %s (after %d checks)\n", why, checks);
        std::exit(1);
    }
}

int poisson(double mean, extremes::Rng& rng)
{
    const double limit = std::exp(-mean);
    double p = 1;
    int k = -1;
    do {
        ++k;
        p *= rng.uniform();
    } while (p > limit);
    return k;
}

// Real tickets: blocks of 20 000 integers from 1 000 000, each cut in 100 hundredths of 200; a count is the number of
// gaps of at least 20 whose lower prime falls in that hundredth, as the engine counts them.
std::vector<rh::Series> realTickets(int tickets)
{
    const int width = 20000, start0 = 1000000, limit = start0 + tickets * width + 400;
    std::vector<char> composite(std::size_t(limit), 0);
    for (int i = 2; i * i < limit; ++i)
        if (!composite[std::size_t(i)])
            for (int j = i * i; j < limit; j += i) composite[std::size_t(j)] = 1;
    std::vector<rh::Series> out;
    for (int t = 0; t < tickets; ++t) {
        const int start = start0 + t * width;
        rh::Series counts(rh::Segments, 0.0);
        int p = start;
        while (composite[std::size_t(p)]) ++p;
        while (p < start + width) {
            int q = p + 1;
            while (composite[std::size_t(q)]) ++q;
            if (q - p >= 20) counts[std::size_t((p - start) / (width / rh::Segments))] += 1;
            p = q;
        }
        out.push_back(counts);
    }
    return out;
}
std::vector<rh::Series> realWheels(int tickets)
{
    std::vector<rh::Series> out;
    for (int t = 0; t < tickets; ++t) out.push_back(rh::sieveWheel(rh::wheelStart(std::uint64_t(1000000 + t * 20000)), 20000));
    return out;
}
}  // namespace

int main(int argc, char** argv)
{
    // Known spectra.
    rh::Series sine(rh::Segments);
    for (int i = 0; i < rh::Segments; ++i) sine[std::size_t(i)] = 5 + std::sin(2 * std::numbers::pi * 10 * i / rh::Segments);
    const auto ps = rh::spectrum(sine);
    need(std::max_element(ps.begin(), ps.end()) - ps.begin() == 9 && std::abs(ps[9] - 50) < 1e-6, "a sine of period 10 is all at frequency 10");
    double sum = 0;
    for (const double v : ps) sum += v;
    need(std::abs(sum - 50) < 1e-6, "the powers average 1 per frequency (Parseval)");
    extremes::Rng noise(3);
    rh::Series white(rh::Segments);
    for (auto& v : white) v = noise.uniform();
    double whiteSum = 0;
    for (const double v : rh::spectrum(white)) whiteSum += v;
    need(std::abs(whiteSum - 50) < 1e-6, "Parseval on noise too");
    rh::Series alternate(rh::Segments);
    for (int i = 0; i < rh::Segments; ++i) alternate[std::size_t(i)] = i % 2;
    need(rh::autocorrelation(alternate)[0] < -0.95 && rh::autocorrelation(alternate)[1] > 0.95, "alternation: -1 at lag 1, +1 at lag 2");
    rh::Series saw(rh::Segments);
    for (int i = 0; i < rh::Segments; ++i) saw[std::size_t(i)] = i % 10;
    const auto periodic = rh::recurrence(saw);
    need(periodic.rate > 0.09 && periodic.determinism == 1, "a periodic series recurs on diagonal lines");
    const auto phased = rh::phaseRandomized(sine, noise);
    const auto pp = rh::spectrum(phased);
    need(std::abs(pp[9] - ps[9]) < 1e-6 && std::abs(rh::variance(phased) - rh::variance(sine)) < 1e-9, "random phases keep the spectrum");
    auto remapped = rh::rankRemapped(white, noise), sortedWhite = white;
    std::sort(remapped.begin(), remapped.end());
    std::sort(sortedWhite.begin(), sortedWhite.end());
    need(remapped == sortedWhite, "the ranked surrogate keeps every value");

    // The wheel, against counting by hand.
    for (const std::uint64_t a : {0ull, 1ull, 29999ull, 1000000ull, 123456789ull})
        for (const std::uint64_t len : {1ull, 200ull, 30030ull, 70001ull}) {
            int byHand = 0;
            for (std::uint64_t k = a; k < a + len; ++k) byHand += std::gcd(k, rh::WheelModulus) == 1;
            need(rh::admissible(a % rh::WheelModulus, len) == byHand, "integers coprime to 30030, counted by hand");
        }
    const auto w = rh::wheel(1000000 % rh::WheelModulus, 20000);
    double wsum = 0;
    for (const double v : w) wsum += v;
    need(wsum == rh::admissible(1000000 % rh::WheelModulus, 20000), "the hundredths tile the ticket");
    const auto ws = rh::spectrum(w);
    need(ws[32] > 5, "hundredths of 200: the wheel comes back every 3 (frequency 33 is strong)");
    rh::Series even(rh::Segments, 0.0);
    for (int i = 0; i < rh::Segments; ++i) even[std::size_t(i)] = rh::admissible((std::uint64_t(i) * 30030) % rh::WheelModulus, 30030);
    need(rh::variance(even) == 0, "hundredths of 30030: no wheel rhythm");
    // The outer primes: on one hundredth, the factor against counting each prime's multiples by hand.
    {
        need(rh::outerPrimes().front() == 17 && rh::outerPrimes().back() == 997 && rh::outerPrimes().size() == 162, "primes 17 to 997");
        const std::uint64_t start = 100000000, a = start + 200 * 7;
        double byHand = 1;
        for (const std::uint32_t q : rh::outerPrimes()) {
            int multiples = 0;
            for (std::uint64_t k = a; k < a + 200; ++k) multiples += k % q == 0;
            byHand *= (1 - multiples / 200.0) / (1 - 1.0 / q);
        }
        const double factor = rh::sieveWheel(rh::wheelStart(start), 20000)[7] / rh::wheel(start % rh::WheelModulus, 20000)[7];
        need(std::abs(factor - byHand) < 1e-12, "outer primes: each factor counted by hand");
        const auto big = rh::sieveWheel(rh::wheelStart(123456789), 100ull * 30030 * 997 * 1000);
        const auto plain = rh::wheel(123456789 % rh::WheelModulus, 100ull * 30030 * 997 * 1000);
        double worst = 0;
        for (int i = 0; i < rh::Segments; ++i) worst = std::max(worst, std::abs(big[std::size_t(i)] / plain[std::size_t(i)] - 1));
        need(worst < 1e-6, "on long hundredths the outer primes change nothing");
    }

    // The library's segmented sieve agrees with the plain sieve of this test, wheel included.
    const auto lib = rh::sieveTickets(1000000, 120, 20000, 20);
    need(lib.counts == realTickets(120), "segmented sieve = plain sieve");
    {
        const rh::InteriorWheel flat(1, 14.0), room(20, 14.0);
        need(std::abs(flat.in(5, 30030) - 5760) < 1e-9 && std::abs(flat.in(17, 200) - rh::admissible(17, 200)) < 1e-9,
             "with no interior, the interior wheel is the plain wheel");
        // By hand for one class: r = 1 is coprime; count the coprime integers among 2 .. 20.
        int k = 0;
        for (std::uint64_t n = 2; n <= 20; ++n) k += std::gcd(n, rh::WheelModulus) == 1;
        const double keep = 1 - 30030.0 / 5760.0 / 14.0;
        need(std::abs(room.in(1, 1) - std::pow(keep, k)) < 1e-12, "interior weight of the class 1, by hand");
        need(lib.wheels.size() == 120 && std::abs(lib.wheels[0][0] - rh::InteriorWheel(20, std::log(1000000.0 + 120 * 20000 / 2.0)).in(1000000 % 30030, 200)) < 1e-9,
             "the sieve's wheel is the interior wheel");
    }
    const auto odd = rh::sieveTickets(1000003, 3, 20017, 20);
    double oddTotal = 0;
    for (const auto& s : odd.counts)
        for (const double v : s) oddTotal += v;
    need(odd.counts.size() == 3 && oddTotal > 100, "widths that do not divide by 100");

    // Edge cases.
    need(rh::analyse({}).error.contains("No report"), "empty");
    need(rh::analyse({rh::Series(rh::Segments, 2.0)}).error.contains("same count"), "flat reports");
    need(rh::analyse(realTickets(2)).error.contains("at least 3"), "too few");

    // Real tickets: nothing to find.
    const auto real = rh::analyse(realTickets(120), 99, 1000, rh::DefaultSeed, realWheels(120));
    need(real.error.isEmpty() && real.tickets == 120 && !real.sampled && real.wheel, "120 real tickets, with their wheel");
    std::printf("real: mean count %.2f  peak k=%d power %.2f ceiling %.2f (%+.2f sigma, adjusted %+.2f)  wheel peak k=%d  after the wheel k=%d %.2f ceiling %.2f (%+.2f)  "
                "acf lag %d (%+.2f sigma)  DET %.3f vs shuffled %.3f (%+.2f) vs phases %.3f (%+.2f)\n",
                real.meanCount, real.peak, real.power[std::size_t(real.peak - 1)], real.ceiling, real.spectrumPeak.c.sigmas, real.spectrumPeak.adjustedSigmas,
                real.wheelPeak, real.residualPeak, real.residualPower[std::size_t(real.residualPeak - 1)], real.residualCeiling,
                real.residualSpectrum.c.sigmas, real.acfPeak, real.acfLargest.c.sigmas, real.recurrence.determinism,
                real.shuffledRecurrence.determinism, real.determinismShuffled.c.sigmas, real.phaseRecurrence.determinism,
                real.determinismPhase.c.sigmas);
    need(real.meanCount > 0.5 && real.meanCount < 10, "a few large gaps per hundredth");
    need(real.peak == 33 && real.wheelPeak == 33, "real primes: the strongest period is the wheel's, every 3 hundredths");
    need(std::abs(real.residualSpectrum.c.sigmas) < 3.5 && std::abs(real.acfLargest.c.sigmas) < 3.5 &&
             std::abs(real.determinismShuffled.c.sigmas) < 3.5,
         "real primes: once the wheel is taken out, no rhythm along a ticket");
    need(std::abs(real.determinismPhase.c.sigmas) < 3.5, "real primes: recurrence as with the same spectrum");
    need(real.residualPower[32] < real.power[32], "the wheel takes most of frequency 33");
    need(real.example.size() == std::size_t(rh::Segments), "an example ticket for the plot");

    // An injected period of 10 hundredths.
    extremes::Rng rng(11);
    std::vector<rh::Series> beating;
    for (int t = 0; t < 100; ++t) {
        rh::Series s(rh::Segments);
        for (int i = 0; i < rh::Segments; ++i) s[std::size_t(i)] = poisson(3 * (1 + 0.5 * std::sin(2 * std::numbers::pi * i / 10 + t)), rng);
        beating.push_back(s);
    }
    const auto b = rh::analyse(beating, 99, 300);
    need(b.peak == 10 && b.spectrumPeak.c.atFloor && b.power[9] > b.ceiling, "the period of 10 stands above the ceiling");

    // An injected memory: each hundredth leans on the previous one.
    std::vector<rh::Series> sticky;
    for (int t = 0; t < 100; ++t) {
        rh::Series s(rh::Segments);
        double level = 3;
        for (int i = 0; i < rh::Segments; ++i) {
            level = std::max(0.2, 0.8 * level + 0.2 * 3 + (rng.uniform() - 0.5) * 2);
            s[std::size_t(i)] = poisson(level, rng);
        }
        sticky.push_back(s);
    }
    const auto m = rh::analyse(sticky, 99, 300);
    need(m.acfLargest.c.atFloor && m.acf[0] > m.acfHigh[0], "the memory stands outside the band at lag 1");
    need(rh::analyse(realTickets(120), 99, 1000, rh::DefaultSeed, realWheels(120)).spectrumPeak.c.p == real.spectrumPeak.c.p,
         "same seed, same worlds");
    need(!rh::analyse(realTickets(10), 19, 30, rh::DefaultSeed, realWheels(9)).wheel, "no wheel when a ticket's is missing");

    // More reports than the cap.
    const auto many = rh::analyse(realTickets(300), 19, 30);
    need(many.sampled && many.tickets == int(rh::MaxTickets) && many.offered == 300, "a seeded sample of 256 reports");

    // The packet.
    ExtremeInput input;
    input.counts = QJsonObject{{"reports", 120}};
    input.positional = realTickets(120);
    input.positionalWheel = realWheels(120);
    const auto packet = rhythmsFor("own", input, 49, 200);
    if (argc == 3 && std::string(argv[1]) == "--json") {  // for looking at the page with real primes
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(rhythmsFor("own", input)).toJson(QJsonDocument::Compact));
    }
    need(packet.value("status") == "ready" && packet.value("label") == OwnReportLabel, "packet");
    need(packet.value("power").toArray().size() == rh::Frequencies && packet.value("acf").toArray().size() == rh::Lags &&
             packet.value("example").toArray().size() == rh::Segments, "packet arrays");
    need(packet.value("wheel").toBool() && packet.value("wheel_power").toArray().size() == rh::Frequencies &&
             packet.value("stats").toObject().contains("spectrum_wheel"), "packet: the wheel");
    need(rhythmsFor("chain", input).value("status") == "unavailable", "the chain publishes no positional counts");
    const auto sieve = rhythmsSievePacket(49, 200);
    std::printf("sieve from 1e8: status %s, tickets %d, mean count %.2f, peak %d, wheel peak %d, after the wheel %+.2f sigma\n",
                qPrintable(sieve.value("status").toString()), sieve.value("tickets").toInt(), sieve.value("mean_count").toDouble(),
                sieve.value("peak").toInt(), sieve.value("wheel_peak").toInt(),
                sieve.value("stats").toObject().value("spectrum_wheel").toObject().value("sigmas").toDouble());
    need(sieve.value("status") == "ready" && sieve.value("source") == "sieve" && sieve.value("tickets") == 256 && sieve.value("wheel").toBool(),
         "the sieve packet");
    need(sieve.value("mean_count").toDouble() > 1 && sieve.value("mean_count").toDouble() < 5, "a few gaps of 28 or more per hundredth");
    need(std::abs(sieve.value("stats").toObject().value("spectrum_wheel").toObject().value("adjusted_sigmas").toDouble()) < 3,
         "from 1e8 too, once the wheel is taken out, nothing is left");
    if (argc == 3 && std::string(argv[1]) == "--json") {
        QFile out(QString::fromLocal8Bit(argv[2]).replace("-packet.json", "-sieve-packet.json"));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(rhythmsSievePacket()).toJson(QJsonDocument::Compact));
    }
    input.positional.clear();
    need(rhythmsFor("own", input).value("status") == "empty", "packet empty");

    std::printf("PASS rhythms: %d checks\n", checks);
    return 0;
}
