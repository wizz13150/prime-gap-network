#pragma once
// Rhythms along a ticket (study of 9 Dec 2026, step 10): Fourier spectrum, autocorrelation and recurrence of the
// 100 positional counts of each report. A count is the number of gaps at least as long as the policy's count
// threshold in one hundredth of the ticket (engine/runtime_host/pgn_index.py: equal bins; pgn_projection.py:
// gap >= count), so the 100 counts are the density of large gaps along the ticket.
//
// Null models: the same counts shuffled within each ticket (any order is as likely); for the recurrence, also a
// series with the same spectrum and random phases. Many frequencies or lags are one look each: the ceiling and the
// verdicts use the largest value over all of them.

#include "science/gap_extremes.h"
#include "science/null_models.h"

#include <QString>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <numbers>
#include <vector>

namespace pgn::science::rhythms {

inline constexpr int Segments = 100;
inline constexpr int Frequencies = Segments / 2;  // periods of 100/1 down to 100/50 = 2 hundredths
inline constexpr int Lags = 30;
inline constexpr int MinTickets = 3;
inline constexpr std::size_t MaxTickets = 256;  // more reports: a seeded sample of this many, said in the packet
inline constexpr std::uint64_t DefaultSeed = 20261209;

using Series = std::vector<double>;

// The wheel of the primes up to 13: above 13, a prime is coprime to 30030. A hundredth whose width is not a multiple
// of 30030 holds a few more or fewer such integers depending on where it starts, and those differences come back with
// a short period (for hundredths of 200 integers, every 3). That is a rhythm of the cutting, not of the primes: the
// counts are compared with it before anything is called a rhythm.
inline constexpr std::uint64_t WheelModulus = 30030;
inline constexpr std::uint64_t WheelPhi = 5760;
inline const std::vector<std::uint32_t>& wheelPrefix()
{
    static const std::vector<std::uint32_t> table = [] {
        std::vector<std::uint32_t> t(std::size_t(2 * WheelModulus + 1), 0u);
        for (std::uint64_t i = 0; i < 2 * WheelModulus; ++i)
            t[std::size_t(i + 1)] = t[std::size_t(i)] + (std::gcd(i % WheelModulus, WheelModulus) == 1 ? 1u : 0u);
        return t;
    }();
    return table;
}
// How many integers of [a, a + length) are coprime to 30030, given a mod 30030.
inline double admissible(std::uint64_t startMod, std::uint64_t length)
{
    const auto& t = wheelPrefix();
    const std::uint64_t rest = length % WheelModulus;
    return double(length / WheelModulus) * double(WheelPhi) + double(t[std::size_t(startMod + rest)] - t[std::size_t(startMod)]);
}
// The same for each hundredth of a ticket [start, start + width), cut as the engine cuts it: bound i is
// start + floor(width * i / 100) (engine/runtime_host/pgn_index.py).
inline Series wheel(std::uint64_t startMod, std::uint64_t width)
{
    Series out(std::size_t(Segments), 0.0);
    const std::uint64_t q = width / Segments, r = width % Segments;
    const auto bound = [&](std::uint64_t i) { return q * i + r * i / Segments; };
    for (std::uint64_t i = 0; i < std::uint64_t(Segments); ++i) {
        const std::uint64_t lo = bound(i), hi = bound(i + 1);
        out[std::size_t(i)] = admissible((startMod + lo % WheelModulus) % WheelModulus, hi - lo);
    }
    return out;
}

// Larger primes do the same, more weakly: with hundredths of 200, the prime 31 comes back at frequency 45 (200 is 14
// mod 31, and 100 * 14 / 31 is about 45). Each prime from 17 to 997 multiplies a hundredth's wheel by its own exact
// share of non-multiples, relative to 1 - 1/q (taking the primes as independent, which is the first order). On a
// hundredth much longer than q the factor is 1, so on large tickets only the cutting that matters is left.
inline const std::vector<std::uint32_t>& outerPrimes()
{
    static const std::vector<std::uint32_t> primes = [] {
        std::vector<std::uint32_t> out;
        for (std::uint32_t n = 17; n < 1000; n += 2) {
            bool prime = true;
            for (std::uint32_t d = 3; d * d <= n && prime; d += 2) prime = n % d != 0;
            if (prime) out.push_back(n);
        }
        return out;
    }();
    return primes;
}
struct WheelStart {
    std::uint64_t mod = 0;                 // start mod 30030
    std::vector<std::uint32_t> residues;  // start mod each of outerPrimes()
};
inline WheelStart wheelStart(std::uint64_t start)
{
    WheelStart w{start % WheelModulus, {}};
    for (const std::uint32_t q : outerPrimes()) w.residues.push_back(std::uint32_t(start % q));
    return w;
}
inline Series sieveWheel(const WheelStart& start, std::uint64_t width)
{
    Series out = wheel(start.mod, width);
    if (start.residues.size() != outerPrimes().size()) return out;
    const std::uint64_t q0 = width / Segments, r0 = width % Segments;
    for (std::uint64_t i = 0; i < std::uint64_t(Segments); ++i) {
        const std::uint64_t lo = q0 * i + r0 * i / Segments, length = q0 * (i + 1) + r0 * (i + 1) / Segments - lo;
        if (length == 0) continue;
        double factor = 1;
        for (std::size_t k = 0; k < start.residues.size(); ++k) {
            const std::uint64_t q = outerPrimes()[k], at = (start.residues[k] + lo % q) % q;  // first integer, mod q
            const std::uint64_t first = (q - at) % q;                                       // offset of the first multiple
            const double multiples = first < length ? double((length - 1 - first) / q + 1) : 0.0;
            factor *= (1 - multiples / double(length)) / (1 - 1.0 / double(q));
        }
        out[std::size_t(i)] *= factor;
    }
    return out;
}

struct Trig {
    std::array<std::array<double, Segments>, Frequencies + 1> c{}, s{};
    Trig()
    {
        for (int k = 0; k <= Frequencies; ++k)
            for (int t = 0; t < Segments; ++t) {
                const double a = 2 * std::numbers::pi * k * t / Segments;
                c[std::size_t(k)][std::size_t(t)] = std::cos(a);
                s[std::size_t(k)][std::size_t(t)] = std::sin(a);
            }
    }
};
inline const Trig& trig()
{
    static const Trig table;
    return table;
}

inline double variance(const Series& x)
{
    double m = 0, v = 0;
    for (const double a : x) m += a;
    m /= double(x.size());
    for (const double a : x) v += (a - m) * (a - m);
    return v / double(x.size());
}

// Power at frequencies 1..50, divided by the series' variance and length: a shuffle keeps the values, so the powers
// of white noise average 1 at every frequency.
inline std::array<double, Frequencies> spectrum(const Series& x)
{
    std::array<double, Frequencies> p{};
    const double v = variance(x);
    if (!(v > 0)) return p;
    double m = 0;
    for (const double a : x) m += a;
    m /= Segments;
    const auto& t = trig();
    for (int k = 1; k <= Frequencies; ++k) {
        double re = 0, im = 0;
        for (int i = 0; i < Segments; ++i) {
            re += (x[std::size_t(i)] - m) * t.c[std::size_t(k)][std::size_t(i)];
            im += (x[std::size_t(i)] - m) * t.s[std::size_t(k)][std::size_t(i)];
        }
        p[std::size_t(k - 1)] = (re * re + im * im) / (v * Segments) * (k == Frequencies ? 0.5 : 1.0);
    }
    return p;
}

inline std::array<double, Lags> autocorrelation(const Series& x)
{
    std::array<double, Lags> out{};
    for (int lag = 1; lag <= Lags; ++lag) {
        const double r = nulls::lagCorrelation(x, std::size_t(lag));
        out[std::size_t(lag - 1)] = std::isfinite(r) ? r : 0;
    }
    return out;
}

// The same spectrum with random phases: keeps every period's strength, destroys how they line up.
inline Series phaseRandomized(const Series& x, extremes::Rng& rng)
{
    const auto& t = trig();
    double m = 0;
    for (const double a : x) m += a;
    m /= Segments;
    std::array<double, Frequencies + 1> amplitude{};
    for (int k = 1; k <= Frequencies; ++k) {
        double re = 0, im = 0;
        for (int i = 0; i < Segments; ++i) {
            re += (x[std::size_t(i)] - m) * t.c[std::size_t(k)][std::size_t(i)];
            im += (x[std::size_t(i)] - m) * t.s[std::size_t(k)][std::size_t(i)];
        }
        amplitude[std::size_t(k)] = std::sqrt(re * re + im * im);
    }
    Series y(x.size(), m);
    for (int k = 1; k <= Frequencies; ++k) {
        // At the Nyquist frequency a phase only flips the sign: anything else would change the variance.
        const double phase = k == Frequencies ? (rng.uniform() < 0.5 ? 0.0 : std::numbers::pi) : 2 * std::numbers::pi * rng.uniform(), a = amplitude[std::size_t(k)] * (k == Frequencies ? 1.0 : 2.0) / Segments;
        for (int i = 0; i < Segments; ++i)
            y[std::size_t(i)] += a * std::cos(2 * std::numbers::pi * k * i / Segments + phase);
    }
    return y;
}

// The same, then given back the original values by rank: the surrogate keeps the counts exactly (ties included,
// which the recurrence plot sees) and nearly the same spectrum.
inline Series rankRemapped(const Series& x, extremes::Rng& rng)
{
    const Series y = phaseRandomized(x, rng);
    std::vector<std::size_t> order(y.size());
    std::iota(order.begin(), order.end(), std::size_t(0));
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return y[a] < y[b]; });
    Series sorted = x, out(x.size(), 0.0);
    std::sort(sorted.begin(), sorted.end());
    for (std::size_t i = 0; i < order.size(); ++i) out[order[i]] = sorted[i];
    return out;
}

// When the gap threshold g is known (the sieve), the wheel counts more than room for a prime: a gap of g or more also
// needs the g - 1 integers after p composite, and how many of them the wheel leaves possible depends on p mod 30030
// (the composite interior of Residue maps). Each class r coprime to 30030 weighs (1 - c / ln x)^k, k the integers of
// r + 1 .. r + g - 1 coprime to 30030 and c = 30030 / 5760 their chance factor; a hundredth's wheel is the sum of its
// integers' weights.
struct InteriorWheel {
    std::vector<double> prefix;  // over two turns of the wheel
    double turn = 0;
    InteriorWheel(int g, double lnX)
    {
        const double keep = 1 - double(WheelModulus) / double(WheelPhi) / lnX;
        std::vector<double> weight(std::size_t(WheelModulus), 0.0);
        for (std::uint64_t r = 0; r < WheelModulus; ++r) {
            if (std::gcd(r, WheelModulus) != 1) continue;
            double w = 1;
            for (int k = 1; k < g; ++k)
                if (std::gcd((r + std::uint64_t(k)) % WheelModulus, WheelModulus) == 1) w *= keep;
            weight[std::size_t(r)] = w;
        }
        prefix.assign(std::size_t(2 * WheelModulus + 1), 0.0);
        for (std::uint64_t i = 0; i < 2 * WheelModulus; ++i) prefix[std::size_t(i + 1)] = prefix[std::size_t(i)] + weight[std::size_t(i % WheelModulus)];
        turn = prefix[std::size_t(WheelModulus)];
    }
    double in(std::uint64_t startMod, std::uint64_t length) const
    {
        const std::uint64_t rest = length % WheelModulus;
        return double(length / WheelModulus) * turn + prefix[std::size_t(startMod + rest)] - prefix[std::size_t(startMod)];
    }
    Series hundredths(std::uint64_t startMod, std::uint64_t width) const
    {
        Series out(std::size_t(Segments), 0.0);
        const std::uint64_t q = width / Segments, r = width % Segments;
        for (std::uint64_t i = 0; i < std::uint64_t(Segments); ++i) {
            const std::uint64_t lo = q * i + r * i / Segments, hi = q * (i + 1) + r * (i + 1) / Segments;
            out[std::size_t(i)] = in((startMod + lo % WheelModulus) % WheelModulus, hi - lo);
        }
        return out;
    }
};

// Real tickets for everyone, from an exact segmented sieve: `tickets` blocks of `width` integers from `start`, each
// cut as the engine cuts it, a count being the gaps of at least `minGap` whose lower prime falls in the hundredth.
struct SieveTickets {
    std::vector<Series> counts, wheels;
};
inline SieveTickets sieveTickets(std::uint64_t start, int tickets, std::uint64_t width, int minGap)
{
    SieveTickets out;
    const std::uint64_t end = start + std::uint64_t(tickets) * width, last = end + 2000;  // room for the last gap
    const InteriorWheel interior(minGap, std::log(double(start) + double(end - start) / 2));
    std::uint64_t root = 1;
    while (root * root <= last) ++root;
    std::vector<char> small(std::size_t(root + 1), 1);
    std::vector<std::uint64_t> primes;
    for (std::uint64_t i = 2; i <= root; ++i)
        if (small[std::size_t(i)]) {
            primes.push_back(i);
            for (std::uint64_t j = i * i; j <= root; j += i) small[std::size_t(j)] = 0;
        }
    std::vector<char> prime(std::size_t(last - start), 1);
    for (const std::uint64_t q : primes)
        for (std::uint64_t j = std::max(q * q, (start + q - 1) / q * q); j < last; j += q) prime[std::size_t(j - start)] = 0;
    for (std::uint64_t i = start; i < std::min<std::uint64_t>(last, 2); ++i) prime[std::size_t(i - start)] = 0;
    for (int t = 0; t < tickets; ++t) {
        const std::uint64_t from = start + std::uint64_t(t) * width;
        Series counts(std::size_t(Segments), 0.0);
        const std::uint64_t q = width / Segments, r = width % Segments;
        std::uint64_t p = from;
        while (p < last && !prime[std::size_t(p - start)]) ++p;
        while (p < from + width) {
            std::uint64_t next = p + 1;
            while (next < last && !prime[std::size_t(next - start)]) ++next;
            if (next >= last) break;
            if (int(next - p) >= minGap) {
                const std::uint64_t at = p - from;
                std::uint64_t i = std::min<std::uint64_t>(at / std::max<std::uint64_t>(q, 1), Segments - 1);
                while (i > 0 && q * i + r * i / Segments > at) --i;  // bound i = floor(width * i / 100)
                while (i + 1 < std::uint64_t(Segments) && q * (i + 1) + r * (i + 1) / Segments <= at) ++i;
                counts[std::size_t(i)] += 1;
            }
            p = next;
        }
        out.counts.push_back(std::move(counts));
        out.wheels.push_back(interior.hundredths(from % WheelModulus, width));
    }
    return out;
}

struct Recurrence {
    double rate = 0;         // share of pairs (i < j) whose counts are within epsilon
    double determinism = 0;  // share of those that sit on a diagonal line of at least 2
};

// Two hundredths recur when their counts differ by at most a quarter of the series' standard deviation.
inline Recurrence recurrence(const Series& x)
{
    Recurrence r;
    const double eps = 0.25 * std::sqrt(variance(x));
    const int n = int(x.size());
    std::vector<char> hit(std::size_t(n * n), 0);
    int recurrent = 0, onLines = 0;
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j)
            if (std::abs(x[std::size_t(i)] - x[std::size_t(j)]) <= eps) {
                hit[std::size_t(i * n + j)] = 1;
                ++recurrent;
            }
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j) {
            if (!hit[std::size_t(i * n + j)]) continue;
            const bool before = i > 0 && hit[std::size_t((i - 1) * n + j - 1)];
            const bool after = j + 1 < n && hit[std::size_t((i + 1) * n + j + 1)];
            onLines += before || after;
        }
    const double pairs = double(n) * (n - 1) / 2;
    r.rate = recurrent / pairs;
    r.determinism = recurrent ? double(onLines) / recurrent : 0;
    return r;
}

struct Verdict {
    nulls::Comparison c;
    double adjustedSigmas = std::nan("");
    const char* adjustedZone = "";
};

struct Result {
    int tickets = 0, offered = 0, flat = 0;  // used, given, left out because every count was equal
    bool sampled = false;
    int worlds = 0, spectrumWorlds = 0;
    std::array<double, Frequencies> power{};               // mean over tickets
    std::array<double, Frequencies> powerHigh{};           // 95 % of shuffled worlds, frequency by frequency
    double ceiling = std::nan("");                          // 95 % of the largest power over all frequencies
    int peak = 0;                                           // frequency of the largest observed power
    std::array<double, Lags> acf{}, acfLow{}, acfHigh{};    // mean over tickets, and the band of shuffles
    int acfPeak = 0;                                        // lag furthest outside chance
    Recurrence recurrence;                                  // mean over tickets
    Recurrence shuffledRecurrence, phaseRecurrence;         // means of the two surrogates
    Verdict spectrumPeak, acfLargest, determinismShuffled, determinismPhase;
    // Against the wheel (when every ticket's start and width are known): the spectrum of the wheel itself, and the
    // spectrum of what the wheel does not explain (count minus the ticket's mean scaled by the hundredth's wheel).
    bool wheel = false;
    std::array<double, Frequencies> wheelPower{}, residualPower{};
    double residualCeiling = std::nan("");
    int residualPeak = 0, wheelPeak = 0;
    Verdict residualSpectrum;
    Series example;                                         // the ticket with the most counts, for the plot
    double meanCount = std::nan("");
    QString error;
};

inline Result analyse(std::vector<Series> input, int worlds = 199, int spectrumWorlds = 1000, std::uint64_t seed = DefaultSeed,
                      std::vector<Series> wheels = {})
{
    Result r;
    r.offered = int(input.size());
    r.worlds = worlds;
    r.spectrumWorlds = spectrumWorlds;
    bool withWheel = !input.empty() && wheels.size() == input.size();
    std::vector<Series> series, wheel;
    for (std::size_t i = 0; i < input.size(); ++i) {
        auto& s = input[i];
        if (s.size() != std::size_t(Segments)) continue;
        if (!(variance(s) > 0)) {
            ++r.flat;
            continue;
        }
        series.push_back(std::move(s));
        if (withWheel) {
            withWheel = wheels[i].size() == std::size_t(Segments);
            wheel.push_back(std::move(wheels[i]));
        }
    }
    extremes::Rng pick(seed);
    if (series.size() > MaxTickets) {
        std::vector<std::size_t> keep(series.size());
        std::iota(keep.begin(), keep.end(), std::size_t(0));
        nulls::shuffle(keep, pick);
        keep.resize(MaxTickets);
        std::vector<Series> s2, w2;
        for (const std::size_t i : keep) {
            s2.push_back(std::move(series[i]));
            if (withWheel) w2.push_back(std::move(wheel[i]));
        }
        series = std::move(s2);
        wheel = std::move(w2);
        r.sampled = true;
    }
    r.tickets = int(series.size());
    if (series.empty()) {
        r.error = r.offered ? QStringLiteral("Every report has the same count in all its hundredths: no rhythm to look for.")
                            : QStringLiteral("No report with its 100 counts yet.");
        return r;
    }
    if (r.tickets < MinTickets) {
        r.error = QStringLiteral("Only %1 reports: at least %2 are needed.").arg(r.tickets).arg(MinTickets);
        return r;
    }
    const double n = double(series.size());
    double total = 0, most = -1;
    for (const auto& s : series) {
        double sum = 0;
        for (const double a : s) sum += a;
        total += sum;
        if (sum > most) {
            most = sum;
            r.example = s;
        }
    }
    r.meanCount = total / (n * Segments);

    // Observed means.
    const auto meanSpectrum = [&](const std::vector<Series>& set) {
        std::array<double, Frequencies> m{};
        for (const auto& s : set) {
            const auto p = spectrum(s);
            for (int k = 0; k < Frequencies; ++k) m[std::size_t(k)] += p[std::size_t(k)] / n;
        }
        return m;
    };
    const auto meanAcf = [&](const std::vector<Series>& set) {
        std::array<double, Lags> m{};
        for (const auto& s : set) {
            const auto a = autocorrelation(s);
            for (int k = 0; k < Lags; ++k) m[std::size_t(k)] += a[std::size_t(k)] / n;
        }
        return m;
    };
    const auto meanRecurrence = [&](const std::vector<Series>& set) {
        Recurrence m;
        for (const auto& s : set) {
            const auto q = recurrence(s);
            m.rate += q.rate / n;
            m.determinism += q.determinism / n;
        }
        return m;
    };
    r.power = meanSpectrum(series);
    std::vector<Series> residual;
    if (withWheel) {
        for (std::size_t i = 0; i < series.size(); ++i) {
            double c = 0, a = 0;
            for (int k = 0; k < Segments; ++k) {
                c += series[i][std::size_t(k)];
                a += wheel[i][std::size_t(k)];
            }
            if (!(a > 0)) {
                withWheel = false;
                break;
            }
            Series rest(std::size_t(Segments), 0.0);
            for (int k = 0; k < Segments; ++k) rest[std::size_t(k)] = series[i][std::size_t(k)] - c * wheel[i][std::size_t(k)] / a;
            residual.push_back(std::move(rest));
        }
    }
    r.wheel = withWheel;
    if (withWheel) {
        r.wheelPower = meanSpectrum(wheel);
        r.residualPower = meanSpectrum(residual);
        r.wheelPeak = int(std::max_element(r.wheelPower.begin(), r.wheelPower.end()) - r.wheelPower.begin()) + 1;
        r.residualPeak = int(std::max_element(r.residualPower.begin(), r.residualPower.end()) - r.residualPower.begin()) + 1;
    }
    r.acf = meanAcf(series);
    r.recurrence = meanRecurrence(series);
    r.peak = int(std::max_element(r.power.begin(), r.power.end()) - r.power.begin()) + 1;

    // Shuffled worlds: the spectrum ceiling from spectrumWorlds of them, the rest from the first `worlds`.
    std::vector<double> peaks, residualPeaks, acfLargest, detShuffled, detPhase;
    std::vector<Series> residualWorld = residual;
    std::array<std::vector<double>, Frequencies> perFrequency;
    std::array<std::vector<double>, Lags> perLag;
    std::vector<Series> world = series;
    double shuffledRate = 0, shuffledDet = 0, phaseRate = 0, phaseDet = 0;
    for (int w = 0; w < std::max(spectrumWorlds, worlds); ++w) {
        for (auto& s : world) nulls::shuffle(s, pick);
        const auto p = meanSpectrum(world);
        peaks.push_back(*std::max_element(p.begin(), p.end()));
        if (withWheel) {
            for (auto& s : residualWorld) nulls::shuffle(s, pick);
            const auto q = meanSpectrum(residualWorld);
            residualPeaks.push_back(*std::max_element(q.begin(), q.end()));
        }
        for (int k = 0; k < Frequencies; ++k) perFrequency[std::size_t(k)].push_back(p[std::size_t(k)]);
        if (w >= worlds) continue;
        const auto a = meanAcf(world);
        for (int k = 0; k < Lags; ++k) perLag[std::size_t(k)].push_back(a[std::size_t(k)]);
        const auto q = meanRecurrence(world);
        detShuffled.push_back(q.determinism);
        shuffledRate += q.rate / worlds;
        shuffledDet += q.determinism / worlds;
        std::vector<Series> phased;
        for (const auto& s : series) phased.push_back(rankRemapped(s, pick));
        const auto f = meanRecurrence(phased);
        detPhase.push_back(f.determinism);
        phaseRate += f.rate / worlds;
        phaseDet += f.determinism / worlds;
    }
    r.shuffledRecurrence = {shuffledRate, shuffledDet};
    r.phaseRecurrence = {phaseRate, phaseDet};
    r.ceiling = nulls::percentile(peaks, 0.95);
    for (int k = 0; k < Frequencies; ++k) r.powerHigh[std::size_t(k)] = nulls::percentile(perFrequency[std::size_t(k)], 0.95);
    // The lag furthest outside chance, in standard deviations of its own worlds; the same measure in every world.
    std::array<double, Lags> mean{}, sd{};
    for (int k = 0; k < Lags; ++k) {
        const auto& v = perLag[std::size_t(k)];
        double m = 0, s = 0;
        for (const double a : v) m += a;
        m /= double(v.size());
        for (const double a : v) s += (a - m) * (a - m);
        mean[std::size_t(k)] = m;
        sd[std::size_t(k)] = std::sqrt(s / double(std::max<std::size_t>(v.size() - 1, 1)));
        r.acfLow[std::size_t(k)] = nulls::percentile(v, 0.025);
        r.acfHigh[std::size_t(k)] = nulls::percentile(v, 0.975);
    }
    const auto largestZ = [&](const std::array<double, Lags>& a, int* at) {
        double best = 0;
        for (int k = 0; k < Lags; ++k) {
            const double z = sd[std::size_t(k)] > 0 ? std::abs(a[std::size_t(k)] - mean[std::size_t(k)]) / sd[std::size_t(k)] : 0;
            if (z > best) {
                best = z;
                if (at) *at = k + 1;
            }
        }
        return best;
    };
    for (int w = 0; w < worlds && !extremes::stopping; ++w) {
        std::array<double, Lags> a{};
        for (int k = 0; k < Lags; ++k) a[std::size_t(k)] = perLag[std::size_t(k)][std::size_t(w)];
        acfLargest.push_back(largestZ(a, nullptr));
    }
    r.spectrumPeak.c = nulls::compare(r.power[std::size_t(r.peak - 1)], peaks);
    r.acfLargest.c = nulls::compare(largestZ(r.acf, &r.acfPeak), acfLargest);
    r.determinismShuffled.c = nulls::compare(r.recurrence.determinism, detShuffled);
    r.determinismPhase.c = nulls::compare(r.recurrence.determinism, detPhase);
    std::vector<nulls::Look> looks = {{"spectrum", r.spectrumPeak.c.p}, {"acf", r.acfLargest.c.p},
                                      {"determinism", r.determinismShuffled.c.p}};
    std::vector<Verdict*> verdicts = {&r.spectrumPeak, &r.acfLargest, &r.determinismShuffled};
    if (withWheel) {
        r.residualCeiling = nulls::percentile(residualPeaks, 0.95);
        r.residualSpectrum.c = nulls::compare(r.residualPower[std::size_t(r.residualPeak - 1)], residualPeaks);
        looks.push_back({"spectrum_wheel", r.residualSpectrum.c.p});
        verdicts.push_back(&r.residualSpectrum);
    }
    looks = nulls::correctLooks(looks);
    for (std::size_t i = 0; i < looks.size(); ++i) {
        verdicts[i]->adjustedSigmas = looks[i].adjustedSigmas;
        verdicts[i]->adjustedZone = nulls::zoneName(looks[i].zone);
    }
    r.determinismPhase.adjustedSigmas = std::abs(r.determinismPhase.c.sigmas);  // one look, signed by the packet
    r.determinismPhase.adjustedZone = nulls::zoneName(nulls::zone(r.determinismPhase.c.sigmas));
    return r;
}

}  // namespace pgn::science::rhythms
