#pragma once
// Benchmark tab · the score, without hardware (study of 9 Dec 2026, section 2, plan step 2).
//
// A trial (GPU, CPU or both together) runs passes of the fixed workload. Its score is the median rate of the
// passes that were not disturbed; its spread is the median absolute deviation, as a share of that median.
// Over 3 % the bench adds up to 2 passes, then marks the result unstable. The drift between the first and
// the last pass, and the time the driver reported a thermal or power limit, give the verdict:
// Stable, Warming or Throttled. The score is the rate scaled to the workload's reference machine (1000).
// Three sentences say what it means: time per ticket, time per Gold (with the honest range of a lottery),
// and rank among measured machines. Pure C++: no Qt, no hardware.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace pgn::mining::bench {

inline constexpr double MaxSpreadPercent = 3.0;   // above: add passes, then "unstable"
inline constexpr int MaxExtraPasses = 2;
inline constexpr double BusyShare = 0.15;         // another application used more of the CPU: pass discarded
inline constexpr double WarmDrift = 3.0;          // percent, first to last pass
inline constexpr double ThrottleDrift = 10.0;
inline constexpr double ThrottleShare = 0.25;     // of the time with a thermal or power limit
inline constexpr double ReferenceScore = 1000.0;
// Gold waits follow an exponential law: 10 % of them are shorter than -ln(0.9) times the mean, 90 % shorter
// than -ln(0.1) times the mean.
inline const double GoldLow = -std::log(0.9);     // 0.105
inline const double GoldHigh = -std::log(0.1);    // 2.303

struct Pass {
    double rate = 0;          // positions per second
    double otherCpu = 0;      // share of the CPU used outside Horizon during the pass
};

inline double median(std::vector<double> v)
{
    if (v.empty()) return std::numeric_limits<double>::quiet_NaN();
    std::sort(v.begin(), v.end());
    const auto n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

inline double medianAbsoluteDeviation(const std::vector<double>& v)
{
    const double m = median(v);
    std::vector<double> d;
    for (double x : v) d.push_back(std::abs(x - m));
    return median(d);
}

struct Trial {
    double rate = std::numeric_limits<double>::quiet_NaN();  // median of the kept passes
    double spreadPercent = std::numeric_limits<double>::quiet_NaN();
    double driftPercent = 0;  // positive: the last kept pass is slower than the first
    int kept = 0, discarded = 0;
    bool valid = false;       // spread within MaxSpreadPercent
};

// Passes in the order they ran.
inline Trial measure(const std::vector<Pass>& passes)
{
    Trial t;
    std::vector<double> rates;
    for (const auto& p : passes) {
        if (!(p.rate > 0) || !std::isfinite(p.rate) || p.otherCpu > BusyShare) {
            ++t.discarded;
            continue;
        }
        rates.push_back(p.rate);
    }
    t.kept = int(rates.size());
    if (rates.empty()) return t;
    t.rate = median(rates);
    t.spreadPercent = 100 * medianAbsoluteDeviation(rates) / t.rate;
    t.driftPercent = rates.size() > 1 ? 100 * (rates.front() - rates.back()) / rates.front() : 0;
    t.valid = rates.size() >= 3 && t.spreadPercent <= MaxSpreadPercent;
    return t;
}

// After the planned passes: should the bench run one more? (base = passes planned for this trial)
inline bool needsAnotherPass(const std::vector<Pass>& passes, int base)
{
    const auto t = measure(passes);
    const int extra = int(passes.size()) - base;
    if (extra >= MaxExtraPasses) return false;
    return t.kept < 3 || t.spreadPercent > MaxSpreadPercent;
}

enum class Verdict { Stable, Warming, Throttled };

inline const char* verdictName(Verdict v)
{
    switch (v) {
    case Verdict::Stable: return "Stable";
    case Verdict::Warming: return "Warming";
    case Verdict::Throttled: return "Throttled";
    }
    return "";
}

// limitShare: share of the sampled seconds when the driver reported a thermal or power limit (0 for a CPU,
// whose drivers do not say; its drift then decides alone).
inline Verdict verdict(double driftPercent, double limitShare)
{
    if (driftPercent > ThrottleDrift || limitShare > ThrottleShare) return Verdict::Throttled;
    if (driftPercent >= WarmDrift || limitShare > 0) return Verdict::Warming;
    return Verdict::Stable;
}

// Holding: the median rate of the last minute of a long run, against the peak score.
inline double holdingPercent(const std::vector<double>& lastMinute, double peakRate)
{
    if (lastMinute.empty() || !(peakRate > 0)) return std::numeric_limits<double>::quiet_NaN();
    return 100 * median(lastMinute) / peakRate;
}

inline double score(double rate, double referenceRate)
{
    return rate > 0 && referenceRate > 0 ? ReferenceScore * rate / referenceRate : std::numeric_limits<double>::quiet_NaN();
}

struct Conditions {
    bool onMains = true;
    bool powerSaver = false;
};

// Ranked by default only when the result says what the machine does when mining normally.
inline bool ranked(const Trial& t, Verdict v, const Conditions& c)
{
    return t.valid && v != Verdict::Throttled && c.onMains && !c.powerSaver;
}

// "4 min 10 s", "8 hours", "3 days": the precision a person reads.
inline std::string duration(double seconds)
{
    if (!(seconds >= 0) || !std::isfinite(seconds)) return "unknown";
    const auto s = std::llround(seconds);
    if (s < 60) return std::to_string(s) + " s";
    if (s < 3600) {
        const auto m = s / 60, r = s % 60;
        return std::to_string(m) + " min" + (r ? " " + std::to_string(r) + " s" : "");
    }
    if (s < 48 * 3600) {
        const auto h = std::llround(seconds / 3600);
        return std::to_string(h) + (h == 1 ? " hour" : " hours");
    }
    const auto d = std::llround(seconds / 86400);
    return std::to_string(d) + " days";
}

struct Meaning {
    std::string ticket, gold, goldRange, rank;
};

// ticketWidth: positions in one ticket. goldDensity: Golds the chain accepted per position it validated,
// over the recent window (nothing when the network cannot be read: no density is invented).
// others: rates of the other measured machines, same workload and current engine.
inline Meaning meaning(double rate, double ticketWidth, std::optional<double> goldDensity, const std::vector<double>& others)
{
    Meaning m;
    if (rate > 0 && ticketWidth > 0) m.ticket = "One ticket in " + duration(ticketWidth / rate) + ".";
    if (goldDensity && *goldDensity > 0 && rate > 0) {
        const double mean = 1 / (rate * *goldDensity);
        m.gold = "One Gold every " + duration(mean) + " or so, mining nonstop.";
        m.goldRange = "Most often between " + duration(GoldLow * mean) + " and " + duration(GoldHigh * mean) +
                      ". An estimate: time spent on audits is not counted.";
    }
    if (!others.empty() && rate > 0) {
        const auto slower = std::count_if(others.begin(), others.end(), [&](double r) { return r < rate; });
        const auto percent = std::llround(100.0 * double(slower) / double(others.size()));
        m.rank = "Faster than " + std::to_string(percent) + "% of measured machines.";
    }
    if (m.gold.empty() && m.rank.empty()) m.rank = "Connect to the network to see the expected time per Gold and your rank.";
    return m;
}

}  // namespace pgn::mining::bench
