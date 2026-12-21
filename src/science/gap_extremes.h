#pragma once

// Extreme-value statistics of prime gaps, one ticket at a time (Number Lens,
// screen "Extremes per ticket", idea N3 of the state of the art).
//
// A ticket is a block of `width` consecutive integers at height x. Its known
// largest gaps are the r largest order statistics of that block. They are fitted
// with the point-process form of the r-largest model (Coles 2001, ch. 3 and 7):
//
//   expected number of gaps >= y in one block   L(y) = [1 + xi (y - mu) / sigma]^(-1/xi)
//   (Gumbel, xi = 0)                             L(y) = exp(-(y - mu) / sigma)
//   log-likelihood = sum over tickets [ -L(v_i) + sum over its gaps z >= v_i of log(-L'(z)) ]
//
// v_i is the level above which the ticket's list is complete: its r-th largest
// gap, or, for a list that stops at a publication threshold, that threshold.
// With r = 1 this is the ordinary block-maximum (GEV) likelihood.
//
// Null models, per block of `width` integers at height x (L = ln x):
//   Cramer: every integer is prime with probability 1/L, so P(gap >= h) = e^(-h/L):
//           Gumbel with scale L and location L ln(width / L).
//   Granville: integers with a prime factor <= L are removed; each survivor is
//           prime with probability rho = 1 / (L prod(1 - 1/p)), keeping the density
//           1/L. Its tail is computed by sampling windows (seeded), not assumed.
//
// Gap convention: g = q - p for consecutive primes p < q. Merit = g / ln p.
// Everything here is pure C++ and deterministic for a given seed.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

namespace pgn::science::extremes {

inline constexpr int MinFitTickets = 20;    // below this, no fit is shown
inline constexpr int MinShapeTickets = 50;  // below this, the GEV shape is not estimated
inline constexpr int MaxWindows = 8;        // parameter evolution: at most 8 groups of tickets
inline constexpr std::uint64_t DefaultSeed = 20261207;
inline constexpr double NaN = std::numeric_limits<double>::quiet_NaN();

struct Ticket {
    std::vector<double> gaps;  // known largest gaps of the ticket, largest first
    double floor = NaN;        // the list holds every gap above floor; NaN: it is a plain top-k list
    double order = 0;          // position in time (or on the number line): windows follow it
    // The ticket is known only because one of its gaps reached this length (on the chain: its Gold target, in
    // gaps). Every fit then conditions on that selection: a sample of selected tickets, read as random blocks,
    // overstates the location and understates the scale (440 tickets with 0.33 expected exceedances: 1.8 and 0.65
    // instead of 0 and 1). NaN: no selection.
    double selected = NaN;
};

// SplitMix64: the same sequence on every platform, from a 64-bit seed.
class Rng {
public:
    explicit Rng(std::uint64_t seed) : m_state(seed) {}
    std::uint64_t next()
    {
        std::uint64_t z = (m_state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }
    double uniform() { return (double(next() >> 11) + 0.5) * 0x1.0p-53; }  // in (0, 1)
    double exponential() { return -std::log(uniform()); }
    std::size_t below(std::size_t n) { return std::min(n - 1, std::size_t(uniform() * double(n))); }

private:
    std::uint64_t m_state;
};

struct Prediction {
    double location = NaN, scale = NaN;
};

// Cramer's model: Gumbel with scale ln x and location ln x * ln(primes in the block).
inline Prediction cramer(double lnX, double width)
{
    if (!(lnX > 1) || !(width > lnX)) return {};
    return {lnX * std::log(width / lnX), lnX};
}

struct Params {
    double location = NaN, scale = NaN, shape = 0;
};

struct Estimate {
    double value = NaN, low = NaN, high = NaN;  // 95 % interval
};

struct Fit {
    bool ok = false;
    Estimate location, scale, shape;  // shape stays 0 (exact) for a Gumbel fit
    double logLikelihood = NaN;
    int tickets = 0;
    std::size_t gaps = 0;
    int shortTickets = 0;  // tickets with fewer than r known gaps
};

// The gaps each ticket contributes for a given r, and its completeness level.
struct Sample {
    std::vector<double> z, level, selected;
    std::vector<std::size_t> start;  // ticket i owns z[start[i] .. start[i+1])
    int shortTickets = 0;
    int tickets() const { return int(level.size()); }
};

inline Sample sample(const std::vector<Ticket>& tickets, int r)
{
    Sample s;
    for (const auto& ticket : tickets) {
        const bool floored = std::isfinite(ticket.floor);
        std::vector<double> kept;
        for (const double g : ticket.gaps)
            if (int(kept.size()) < r && std::isfinite(g) && (!floored || g > ticket.floor)) kept.push_back(g);
        if (kept.empty() && !floored) continue;
        std::sort(kept.begin(), kept.end(), std::greater<>());
        const bool full = int(kept.size()) >= r;
        if (!full) ++s.shortTickets;
        s.start.push_back(s.z.size());
        s.level.push_back(full || !floored ? kept.back() : ticket.floor);
        s.selected.push_back(ticket.selected);
        s.z.insert(s.z.end(), kept.begin(), kept.end());
    }
    s.start.push_back(s.z.size());
    return s;
}

// Expected count of gaps >= y per block, and the log of its density, under Params.
namespace detail {
inline bool gumbel(double shape) { return std::abs(shape) < 1e-9; }
inline double count(double y, const Params& p)
{
    const double u = (y - p.location) / p.scale;
    if (gumbel(p.shape)) return std::exp(-u);
    const double t = p.shape * u;
    if (!(t > -1)) return p.shape > 0 ? std::numeric_limits<double>::infinity() : 0.0;
    return std::exp(-std::log1p(t) / p.shape);
}
inline double logDensity(double y, const Params& p)
{
    const double u = (y - p.location) / p.scale;
    if (gumbel(p.shape)) return -std::log(p.scale) - u;
    const double t = p.shape * u;
    if (!(t > -1)) return -std::numeric_limits<double>::infinity();
    return -std::log(p.scale) - (1 / p.shape + 1) * std::log1p(t);
}
}  // namespace detail

inline double logLikelihood(const Sample& s, const Params& p)
{
    if (!(p.scale > 0) || !std::isfinite(p.location) || !std::isfinite(p.shape)) return -std::numeric_limits<double>::infinity();
    double total = 0;
    for (int i = 0; i < s.tickets(); ++i) {
        total -= detail::count(s.level[i], p);
        // Selected ticket: divide by the chance that it was selected, P(at least one gap >= selected) = 1 - e^-L.
        if (i < int(s.selected.size()) && std::isfinite(s.selected[i]))
            total -= std::log(-std::expm1(-detail::count(s.selected[i], p)));
        for (std::size_t j = s.start[i]; j < s.start[i + 1]; ++j) total += detail::logDensity(s.z[j], p);
        if (!std::isfinite(total)) return -std::numeric_limits<double>::infinity();
    }
    return total;
}

namespace detail {
// Downhill simplex on a function to MINIMISE.
template <typename F>
std::vector<double> nelderMead(F f, std::vector<double> x0, const std::vector<double>& step, int iterations = 4000)
{
    const std::size_t n = x0.size();
    std::vector<std::vector<double>> pts(n + 1, x0);
    for (std::size_t i = 0; i < n; ++i) pts[i + 1][i] += step[i];
    std::vector<double> val(n + 1);
    for (std::size_t i = 0; i <= n; ++i) val[i] = f(pts[i]);
    std::vector<std::size_t> idx(n + 1);
    for (int it = 0; it < iterations; ++it) {
        std::iota(idx.begin(), idx.end(), 0);
        std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return val[a] < val[b]; });
        const auto best = idx[0], worst = idx[n], second = idx[n - 1];
        if (std::abs(val[worst] - val[best]) <= 1e-12 * (1 + std::abs(val[best]))) {
            double size = 0;
            for (std::size_t i = 0; i <= n; ++i)
                for (std::size_t k = 0; k < n; ++k) size = std::max(size, std::abs(pts[i][k] - pts[best][k]) / (std::abs(step[k]) + 1e-300));
            if (size < 1e-7) break;
        }
        std::vector<double> centre(n, 0.0);
        for (std::size_t i = 0; i <= n; ++i)
            if (i != worst)
                for (std::size_t k = 0; k < n; ++k) centre[k] += pts[i][k] / double(n);
        const auto towards = [&](double a) {
            std::vector<double> x(n);
            for (std::size_t k = 0; k < n; ++k) x[k] = centre[k] + a * (pts[worst][k] - centre[k]);
            return x;
        };
        auto reflected = towards(-1);
        const double fr = f(reflected);
        if (fr < val[best]) {
            auto expanded = towards(-2);
            const double fe = f(expanded);
            if (fe < fr) pts[worst] = expanded, val[worst] = fe;
            else pts[worst] = reflected, val[worst] = fr;
        } else if (fr < val[second]) {
            pts[worst] = reflected, val[worst] = fr;
        } else {
            auto contracted = fr < val[worst] ? towards(-0.5) : towards(0.5);
            const double fc = f(contracted);
            if (fc < std::min(fr, val[worst])) {
                pts[worst] = contracted, val[worst] = fc;
            } else {
                for (std::size_t i = 0; i <= n; ++i) {
                    if (i == best) continue;
                    for (std::size_t k = 0; k < n; ++k) pts[i][k] = pts[best][k] + 0.5 * (pts[i][k] - pts[best][k]);
                    val[i] = f(pts[i]);
                }
            }
        }
    }
    std::size_t best = 0;
    for (std::size_t i = 1; i <= n; ++i)
        if (val[i] < val[best]) best = i;
    return pts[best];
}

// Inverse of a small symmetric matrix (Gauss-Jordan); empty if singular.
inline std::vector<std::vector<double>> inverse(std::vector<std::vector<double>> a)
{
    const std::size_t n = a.size();
    std::vector<std::vector<double>> inv(n, std::vector<double>(n, 0.0));
    for (std::size_t i = 0; i < n; ++i) inv[i][i] = 1;
    for (std::size_t c = 0; c < n; ++c) {
        std::size_t pivot = c;
        for (std::size_t r = c + 1; r < n; ++r)
            if (std::abs(a[r][c]) > std::abs(a[pivot][c])) pivot = r;
        if (!(std::abs(a[pivot][c]) > 1e-300)) return {};
        std::swap(a[c], a[pivot]);
        std::swap(inv[c], inv[pivot]);
        const double d = a[c][c];
        for (std::size_t k = 0; k < n; ++k) a[c][k] /= d, inv[c][k] /= d;
        for (std::size_t r = 0; r < n; ++r) {
            if (r == c) continue;
            const double m = a[r][c];
            for (std::size_t k = 0; k < n; ++k) a[r][k] -= m * a[c][k], inv[r][k] -= m * inv[c][k];
        }
    }
    return inv;
}

// 95 % Wald intervals from the observed information (numerical Hessian).
template <typename F>
std::vector<double> standardErrors(F logLik, const std::vector<double>& theta, const std::vector<double>& h)
{
    const std::size_t n = theta.size();
    std::vector<std::vector<double>> info(n, std::vector<double>(n));
    const auto at = [&](std::size_t i, double di, std::size_t j, double dj) {
        auto x = theta;
        x[i] += di;
        x[j] += dj;
        return logLik(x);
    };
    const double f0 = logLik(theta);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i; j < n; ++j) {
            const double second = i == j ? (at(i, h[i], i, 0) - 2 * f0 + at(i, -h[i], i, 0)) / (h[i] * h[i])
                                         : (at(i, h[i], j, h[j]) - at(i, h[i], j, -h[j]) - at(i, -h[i], j, h[j]) +
                                            at(i, -h[i], j, -h[j])) / (4 * h[i] * h[j]);
            info[i][j] = info[j][i] = -second;
        }
    const auto cov = inverse(info);
    std::vector<double> se(n, NaN);
    if (cov.empty()) return se;
    for (std::size_t i = 0; i < n; ++i)
        if (cov[i][i] > 0 && std::isfinite(cov[i][i])) se[i] = std::sqrt(cov[i][i]);
    return se;
}

inline Estimate interval(double value, double se)
{
    if (!std::isfinite(se)) return {value, NaN, NaN};
    return {value, value - 1.959963984540054 * se, value + 1.959963984540054 * se};
}

inline double spread(const Sample& s)
{
    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    for (const double v : s.z) lo = std::min(lo, v), hi = std::max(hi, v);
    for (const double v : s.level) lo = std::min(lo, v), hi = std::max(hi, v);
    return hi - lo;
}
}  // namespace detail

// Gumbel fit. For a fixed scale the location has a closed form, so the
// likelihood is maximised over one variable (log scale), by grid then golden section.
inline Fit fitGumbel(const Sample& s, bool intervals = true)
{
    Fit fit;
    fit.tickets = s.tickets();
    fit.gaps = s.z.size();
    fit.shortTickets = s.shortTickets;
    const double width = detail::spread(s);
    if (s.tickets() < 2 || s.z.size() < 2 || !(width > 0)) return fit;
    const double n = double(s.z.size());
    const double lowest = *std::min_element(s.level.begin(), s.level.end());
    double sumZ = 0;
    for (const double v : s.z) sumZ += v;
    const auto locationFor = [&](double sigma) {
        double a = 0;
        for (const double v : s.level) a += std::exp(-(v - lowest) / sigma);
        return sigma * (std::log(n) - std::log(a)) + lowest;
    };
    const auto profile = [&](double logSigma) {
        const double sigma = std::exp(logSigma), mu = locationFor(sigma);
        return -n - n * logSigma - (sumZ - n * mu) / sigma;
    };
    double lo = std::log(width * 1e-4), hi = std::log(width * 20 + 1);
    int bestK = 0;
    double bestV = -std::numeric_limits<double>::infinity();
    constexpr int Grid = 80;
    for (int k = 0; k <= Grid; ++k) {
        const double v = profile(lo + (hi - lo) * k / Grid);
        if (v > bestV) bestV = v, bestK = k;
    }
    double a = lo + (hi - lo) * std::max(0, bestK - 1) / Grid, b = lo + (hi - lo) * std::min(Grid, bestK + 1) / Grid;
    for (int it = 0; it < 200; ++it) {
        const double c = b - (b - a) * 0.6180339887498949, d = a + (b - a) * 0.6180339887498949;
        if (profile(c) > profile(d)) b = d;
        else a = c;
    }
    double sigma = std::exp((a + b) / 2), mu = locationFor(sigma);
    if (!std::isfinite(sigma) || !std::isfinite(mu)) return fit;
    // With selected tickets the closed form no longer holds: start from it and maximise the conditional likelihood.
    if (std::any_of(s.selected.begin(), s.selected.end(), [](double v) { return std::isfinite(v); })) {
        const auto objective = [&](const std::vector<double>& t) {
            const double ll = logLikelihood(s, {t[0], std::exp(t[1]), 0});
            return std::isfinite(ll) ? -ll : std::numeric_limits<double>::infinity();
        };
        std::vector<double> x{mu, std::log(sigma)};
        for (int restart = 0; restart < 3; ++restart) x = detail::nelderMead(objective, x, {0.5 * sigma, 0.2});
        if (!std::isfinite(objective(x))) return fit;
        mu = x[0];
        sigma = std::exp(x[1]);
    }
    fit.ok = true;
    fit.logLikelihood = logLikelihood(s, {mu, sigma, 0});
    fit.location = {mu};
    fit.scale = {sigma};
    fit.shape = {0, 0, 0};
    if (intervals) {
        const auto se = detail::standardErrors([&](const std::vector<double>& t) { return logLikelihood(s, {t[0], t[1], 0}); },
                                               {mu, sigma}, {1e-3 * sigma, 1e-3 * sigma});
        fit.location = detail::interval(mu, se[0]);
        fit.scale = detail::interval(sigma, se[1]);
    }
    return fit;
}

// GEV fit (free shape, |xi| <= 1), started from the Gumbel optimum.
inline Fit fitGev(const Sample& s, bool intervals = true)
{
    const auto gumbel = fitGumbel(s, false);
    Fit fit = gumbel;
    fit.ok = false;
    if (!gumbel.ok) return fit;
    const auto objective = [&](const std::vector<double>& t) {
        if (!(std::abs(t[2]) <= 1)) return std::numeric_limits<double>::infinity();
        const double ll = logLikelihood(s, {t[0], std::exp(t[1]), t[2]});
        return std::isfinite(ll) ? -ll : std::numeric_limits<double>::infinity();
    };
    const double sigma0 = gumbel.scale.value;
    std::vector<double> x{gumbel.location.value, std::log(sigma0), 0.0};
    for (int restart = 0; restart < 3; ++restart)
        x = detail::nelderMead(objective, x, {0.2 * sigma0, 0.1, restart == 0 ? 0.05 : 0.01});
    double ll = -objective(x);
    if (!std::isfinite(ll) || ll < gumbel.logLikelihood - 1e-9) {  // never worse than the nested Gumbel model
        x = {gumbel.location.value, std::log(sigma0), 0.0};
        ll = gumbel.logLikelihood;
    }
    const double mu = x[0], sigma = std::exp(x[1]), xi = x[2];
    fit.ok = true;
    fit.logLikelihood = ll;
    fit.location = {mu};
    fit.scale = {sigma};
    fit.shape = {xi};
    if (intervals) {
        const auto se = detail::standardErrors([&](const std::vector<double>& t) { return logLikelihood(s, {t[0], t[1], t[2]}); },
                                               {mu, sigma, xi}, {1e-3 * sigma, 1e-3 * sigma, 1e-3});
        fit.location = detail::interval(mu, se[0]);
        fit.scale = detail::interval(sigma, se[1]);
        fit.shape = detail::interval(xi, se[2]);
    }
    return fit;
}

// Observed minus expected, in standard errors: (estimate - expected) / se, with
// se read back from the 95 % interval. NaN when the interval is unknown. This is
// the "sigma scale" every Number Lens tool shows against its null model.
inline double deviationSigmas(const Estimate& e, double expected)
{
    const double se = (e.high - e.low) / (2 * 1.959963984540054);
    if (!std::isfinite(e.value) || !std::isfinite(expected) || !(se > 0)) return NaN;
    return (e.value - expected) / se;
}

// Plotting positions of n sorted maxima (Gringorten) as Gumbel reduced variates.
inline std::vector<double> reducedVariates(std::size_t n)
{
    std::vector<double> y(n);
    for (std::size_t i = 0; i < n; ++i) y[i] = -std::log(-std::log((double(i + 1) - 0.44) / (double(n) + 0.12)));
    return y;
}

inline double percentile(std::vector<double> values, double q)
{
    values.erase(std::remove_if(values.begin(), values.end(), [](double v) { return !std::isfinite(v); }), values.end());
    if (values.empty()) return NaN;
    std::sort(values.begin(), values.end());
    const double at = q * double(values.size() - 1);
    const auto i = std::size_t(at);
    return i + 1 < values.size() ? values[i] + (at - double(i)) * (values[i + 1] - values[i]) : values.back();
}

// Expected number of gaps >= h in one block, on a grid of h (log scale).
struct Tail {
    double start = 0, step = 2;
    std::vector<double> logCount;

    bool empty() const { return logCount.size() < 2; }
    double logAt(double h) const
    {
        const double at = (h - start) / step;
        const auto last = double(logCount.size() - 1);
        const auto i = std::size_t(std::clamp(std::floor(at), 0.0, last - 1));
        return logCount[i] + (at - double(i)) * (logCount[i + 1] - logCount[i]);
    }
    // The h at which the expected count equals `count` (the inverse of the tail).
    double quantile(double count) const
    {
        const double target = std::log(count);
        std::size_t lo = 0, hi = logCount.size() - 1;
        if (target >= logCount[0]) hi = 1;
        else if (target <= logCount[hi]) lo = hi - 1;
        else
            while (hi - lo > 1) {
                const auto mid = (lo + hi) / 2;
                (logCount[mid] >= target ? lo : hi) = mid;
            }
        const double slope = (logCount[hi] - logCount[lo]) / step;
        if (!(slope < 0)) return start + step * double(lo);
        return start + step * double(lo) + (target - logCount[lo]) / slope;
    }
};

inline Tail cramerTail(double lnX, double width, double from, double to, double step = 2)
{
    Tail tail{from, step, {}};
    for (double h = from; h <= to + 1e-9; h += step) tail.logCount.push_back(std::log(width / lnX) - h / lnX);
    return tail;
}

struct GranvilleModel {
    int sieveLimit = 0;  // largest prime removed by the sieve
    double rho = NaN;    // probability that a survivor is prime
    Tail tail;
};

// Granville's model: sieve by the primes <= ln x, survivors prime with probability rho.
// The tail is the average, over `samples` random windows that start at a survivor,
// of P(no prime among the survivors of the next h - 1 integers) = (1 - rho)^count.
inline GranvilleModel granville(double lnX, double width, double from, double to, int samples, std::uint64_t seed)
{
    GranvilleModel model;
    const int limit = int(std::floor(lnX));
    if (limit < 2 || !(width > lnX) || samples < 1 || !(to > from) || to > 1e6) return model;
    std::vector<int> primes;
    for (int p = 2; p <= limit; ++p) {
        bool prime = true;
        for (const int q : primes) prime = prime && p % q != 0;
        if (prime) primes.push_back(p);
    }
    double survive = 1;
    for (const int p : primes) survive *= 1 - 1.0 / p;
    const double rho = 1 / (lnX * survive);
    if (!(rho > 0 && rho < 1)) return model;
    model.sieveLimit = primes.back();
    model.rho = rho;
    const int window = int(std::ceil(to)) + 1;
    std::vector<double> power(window + 1);
    for (int c = 0; c <= window; ++c) power[c] = std::exp(double(c) * std::log1p(-rho));
    const double step = 2;
    std::vector<int> grid;
    for (double h = from; h <= to + 1e-9; h += step) grid.push_back(int(std::lround(h)));
    std::vector<double> sum(grid.size(), 0.0);
    std::vector<char> alive(window);
    std::vector<int> survivors(window + 1);
    Rng rng(seed);
    for (int k = 0; k < samples; ++k) {
        std::fill(alive.begin(), alive.end(), 1);
        for (const int p : primes) {
            const int residue = 1 + int(rng.below(std::size_t(p - 1)));  // the start is not divisible by p
            for (int d = p - residue; d < window; d += p) alive[d] = 0;
        }
        survivors[0] = survivors[1] = 0;
        for (int d = 1; d < window; ++d) survivors[d + 1] = survivors[d] + alive[d];
        for (std::size_t j = 0; j < grid.size(); ++j) sum[j] += power[survivors[std::min(grid[j], window)]];
    }
    model.tail = {from, step, {}};
    for (const double s : sum) model.tail.logCount.push_back(std::log(width / lnX) + std::log(s / samples));
    return model;
}

// The Gumbel that matches a tail where one gap is expected per block.
inline Prediction localGumbel(const Tail& tail, double across)
{
    if (tail.empty()) return {};
    const double mu = tail.quantile(1);
    const double slope = (tail.logAt(mu + across) - tail.logAt(mu - across)) / (2 * across);
    return slope < 0 ? Prediction{mu, -1 / slope} : Prediction{};
}

// n block maxima drawn from a tail: the largest gap is the h where the count equals an Exp(1) draw.
inline std::vector<double> simulateMaxima(const Tail& tail, std::size_t n, std::uint64_t seed)
{
    std::vector<double> maxima;
    if (tail.empty()) return maxima;
    Rng rng(seed);
    for (std::size_t i = 0; i < n; ++i) maxima.push_back(tail.quantile(rng.exponential()));
    std::sort(maxima.begin(), maxima.end());
    return maxima;
}

// The same, for selected tickets: each maximum is drawn given that it reaches that ticket's selection length, so the
// null points are selected exactly like the chain's tickets.
inline std::vector<double> simulateSelectedMaxima(const Tail& tail, const std::vector<double>& selected, std::uint64_t seed)
{
    std::vector<double> maxima;
    if (tail.empty()) return maxima;
    Rng rng(seed);
    for (const double t : selected) {
        const double e = rng.exponential();
        if (!std::isfinite(t)) {
            maxima.push_back(tail.quantile(e));
            continue;
        }
        const double reach = -std::expm1(-std::exp(tail.logAt(t)));  // P(max >= t)
        const double u = -std::expm1(-e);                            // uniform on (0, 1)
        maxima.push_back(tail.quantile(-std::log1p(-u * reach)));
    }
    std::sort(maxima.begin(), maxima.end());
    return maxima;
}

// Plotting positions of sorted maxima of selected tickets under a fitted Gumbel (mu, sigma): the i-th maximum takes the
// reduced variate of the y where the mixture of the tickets' conditional laws reaches the Gringorten probability.
// Without selection this is the ordinary Gringorten position.
inline std::vector<double> selectedReducedVariates(const std::vector<double>& selected, double mu, double sigma)
{
    const std::size_t n = selected.size();
    auto y = reducedVariates(n);
    if (!(sigma > 0) || !std::isfinite(mu) ||
        std::none_of(selected.begin(), selected.end(), [](double v) { return std::isfinite(v); }))
        return y;
    const auto F = [&](double v) { return std::exp(-std::exp(-(v - mu) / sigma)); };
    const auto mixture = [&](double v) {
        double total = 0;
        for (const double t : selected) {
            if (!std::isfinite(t)) { total += F(v); continue; }
            const double ft = F(t);
            total += v <= t ? 0 : (F(v) - ft) / (1 - ft);
        }
        return total / double(n);
    };
    for (std::size_t i = 0; i < n; ++i) {
        const double q = (double(i + 1) - 0.44) / (double(n) + 0.12);
        double lo = mu - 20 * sigma, hi = mu + 60 * sigma;
        for (int it = 0; it < 100; ++it) {
            const double mid = (lo + hi) / 2;
            (mixture(mid) < q ? lo : hi) = mid;
        }
        y[i] = -std::log(-std::log(std::clamp(F((lo + hi) / 2), 1e-300, 1 - 1e-16)));
    }
    return y;
}

struct Band {
    std::vector<double> reduced, low, high;  // pointwise 95 % band of the fitted Gumbel line
    Estimate shape;                           // percentile interval of the GEV shape (r = 1)
    int resamples = 0;
};

// Resamples the tickets with replacement, refits on the per-ticket maxima.
inline Band bootstrap(const std::vector<double>& maxima, const std::vector<double>& reduced, int resamples, std::uint64_t seed,
                      bool shape, const std::vector<double>& selected = {})
{
    Band band;
    band.reduced = reduced;
    if (maxima.size() < std::size_t(MinFitTickets) || resamples < 2) return band;
    Rng rng(seed);
    std::vector<std::vector<double>> lines(reduced.size());
    std::vector<double> shapes;
    std::vector<Ticket> drawn(maxima.size());
    for (int b = 0; b < resamples; ++b) {
        for (auto& t : drawn) {
            const auto k = rng.below(maxima.size());
            t.gaps.assign(1, maxima[k]);
            t.selected = k < selected.size() ? selected[k] : NaN;
        }
        const auto s = sample(drawn, 1);
        const auto g = fitGumbel(s, false);
        if (!g.ok) continue;
        for (std::size_t j = 0; j < reduced.size(); ++j) lines[j].push_back(g.location.value + g.scale.value * reduced[j]);
        if (shape) {
            const auto v = fitGev(s, false);
            if (v.ok) shapes.push_back(v.shape.value);
        }
        ++band.resamples;
    }
    for (const auto& line : lines) {
        band.low.push_back(percentile(line, 0.025));
        band.high.push_back(percentile(line, 0.975));
    }
    if (shape && shapes.size() >= 2) band.shape = {percentile(shapes, 0.5), percentile(shapes, 0.025), percentile(shapes, 0.975)};
    return band;
}

struct Window {
    double firstOrder = NaN, lastOrder = NaN;
    int tickets = 0;
    Fit gumbel, gev;
};

// Consecutive groups of tickets (by order), each fitted on its own.
inline std::vector<Window> windows(std::vector<Ticket> tickets, int r)
{
    std::vector<Window> out;
    const int n = int(tickets.size());
    const int size = std::max(MinShapeTickets, (n + MaxWindows - 1) / MaxWindows);
    const int count = n / size;
    if (count < 2) return out;
    std::stable_sort(tickets.begin(), tickets.end(), [](const Ticket& a, const Ticket& b) { return a.order < b.order; });
    for (int w = 0; w < count; ++w) {
        const int from = w * size, to = w + 1 == count ? n : from + size;
        const std::vector<Ticket> part(tickets.begin() + from, tickets.begin() + to);
        const auto s = sample(part, r);
        Window window;
        window.firstOrder = part.front().order;
        window.lastOrder = part.back().order;
        window.tickets = int(part.size());
        window.gumbel = fitGumbel(s);
        window.gev = fitGev(s);
        out.push_back(window);
    }
    return out;
}

struct Options {
    double lnX = NaN, width = NaN;
    std::vector<int> ranks{1, 5, 20, 100};
    int resamples = 200;
    int nullSamples = 20000;  // Granville windows
    std::uint64_t seed = DefaultSeed;
};

struct RankResult {
    int r = 1;
    Fit gumbel, gev;
    std::vector<Window> windows;
};

struct Analysis {
    enum class Status { Empty, TooFew, Ready };
    Status status = Status::Empty;
    int tickets = 0;
    std::size_t gaps = 0;
    std::vector<double> maxima, reduced;           // per-ticket maxima, ascending, and their plotting positions
    Prediction cramer, granville;                  // Gumbel location and scale of each null model
    GranvilleModel granvilleModel;
    std::vector<double> nullCramer, nullGranville; // simulated maxima, as many as tickets, ascending
    Band band;
    std::vector<RankResult> ranks;
};

inline Analysis analyse(const std::vector<Ticket>& input, const Options& options)
{
    Analysis a;
    std::vector<Ticket> tickets;
    for (const auto& t : input)
        if (!t.gaps.empty() && std::isfinite(t.gaps.front())) tickets.push_back(t);
    for (auto& t : tickets) std::sort(t.gaps.begin(), t.gaps.end(), std::greater<>());
    a.tickets = int(tickets.size());
    std::vector<double> rawMaxima, selected;
    for (const auto& t : tickets) {
        rawMaxima.push_back(t.gaps.front());
        selected.push_back(t.selected);
        a.gaps += t.gaps.size();
    }
    a.maxima = rawMaxima;
    std::sort(a.maxima.begin(), a.maxima.end());
    a.reduced = reducedVariates(a.maxima.size());
    const bool chosen = std::any_of(selected.begin(), selected.end(), [](double v) { return std::isfinite(v); });
    a.cramer = cramer(options.lnX, options.width);
    if (std::isfinite(a.cramer.location)) {
        const double from = std::max(2.0, std::round((a.cramer.location - 10 * a.cramer.scale) / 2) * 2);
        const double to = a.cramer.location + 12 * a.cramer.scale;
        a.granvilleModel = granville(options.lnX, options.width, from, to, options.nullSamples, options.seed ^ 0x6772616e76696c6cULL);
        a.granville = localGumbel(a.granvilleModel.tail, options.lnX);
        const auto cramerModel = cramerTail(options.lnX, options.width, from, to);
        a.nullCramer = chosen ? simulateSelectedMaxima(cramerModel, selected, options.seed ^ 0x6372616d6572ULL)
                              : simulateMaxima(cramerModel, a.maxima.size(), options.seed ^ 0x6372616d6572ULL);
        a.nullGranville = chosen ? simulateSelectedMaxima(a.granvilleModel.tail, selected, options.seed ^ 0x6e756c6cULL)
                                 : simulateMaxima(a.granvilleModel.tail, a.maxima.size(), options.seed ^ 0x6e756c6cULL);
    }
    if (a.tickets == 0) return a;
    a.status = a.tickets < MinFitTickets ? Analysis::Status::TooFew : Analysis::Status::Ready;
    if (a.status != Analysis::Status::Ready) return a;
    if (chosen) {  // plotting positions under the fitted law, conditioned like the tickets
        const auto one = fitGumbel(sample(tickets, 1), false);
        if (one.ok) a.reduced = selectedReducedVariates(selected, one.location.value, one.scale.value);
    }
    a.band = bootstrap(rawMaxima, a.reduced, options.resamples, options.seed, a.tickets >= MinShapeTickets, selected);
    for (const int r : options.ranks) {
        if (r < 1) continue;
        RankResult rank;
        rank.r = r;
        const auto s = sample(tickets, r);
        rank.gumbel = fitGumbel(s);
        if (a.tickets >= MinShapeTickets) rank.gev = fitGev(s);
        rank.windows = windows(tickets, r);
        a.ranks.push_back(std::move(rank));
    }
    return a;
}

}  // namespace pgn::science::extremes
