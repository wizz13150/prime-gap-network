#pragma once
// An exact segmented sieve of Eratosthenes, shared by the Number Lens tools that need every prime of a window
// (study of 9 Dec 2026, steps 10 and 11). Plain and slow on purpose: every prime is checked against every small prime,
// no probabilistic test, no wheel trick to get wrong.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace pgn::science::sieve {

// The primes up to n, inclusive.
inline std::vector<std::uint64_t> primesUpTo(std::uint64_t n)
{
    std::vector<std::uint64_t> out;
    if (n < 2) return out;
    std::vector<char> composite(std::size_t(n + 1), 0);
    for (std::uint64_t i = 2; i <= n; ++i) {
        if (composite[std::size_t(i)]) continue;
        out.push_back(i);
        for (std::uint64_t j = i * i; j <= n; j += i) composite[std::size_t(j)] = 1;
    }
    return out;
}

inline std::uint64_t isqrt(std::uint64_t n)
{
    auto r = std::uint64_t(std::sqrt(double(n)));
    while (r > 0 && r * r > n) --r;
    while ((r + 1) * (r + 1) <= n) ++r;
    return r;
}

// Calls f(p) for every prime p in [lo, hi), in order, segment by segment. Stops early when f returns false.
template <typename F>
void forEachPrime(std::uint64_t lo, std::uint64_t hi, F f, std::uint64_t segment = std::uint64_t(1) << 20)
{
    if (hi <= lo) return;
    const auto small = primesUpTo(isqrt(hi - 1) + 1);
    auto mark = std::vector<char>(std::size_t(segment));
    for (std::uint64_t base = lo; base < hi; base += segment) {
        const std::uint64_t end = std::min(hi, base + segment);
        std::fill(mark.begin(), mark.begin() + std::ptrdiff_t(end - base), char(1));
        for (const std::uint64_t q : small) {
            if (q * q >= end) break;
            std::uint64_t j = std::max(q * q, (base + q - 1) / q * q);
            for (; j < end; j += q) mark[std::size_t(j - base)] = 0;
        }
        for (std::uint64_t n = base; n < end; ++n)
            if (n >= 2 && mark[std::size_t(n - base)] && !f(n)) return;
    }
}

}  // namespace pgn::science::sieve
