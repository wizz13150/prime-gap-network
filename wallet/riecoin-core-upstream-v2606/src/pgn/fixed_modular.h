// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <boost/multiprecision/cpp_int.hpp>
#include <cstdint>
#include <utility>
#include <vector>

namespace pgn::core {
// base^exponent mod modulus for an odd modulus of at most 128 bits, with fixed-size Montgomery products. The search
// domain is near 2^67 and every block a new node reads repeats this power thousands of times: on arbitrary-size
// integers it is most of a first synchronisation. The value is exact, the same as boost::multiprecision::powm, so no
// verdict of the chain depends on which of the two worked.
namespace fixed_modular {
using Word = std::uint64_t;
__extension__ typedef unsigned __int128 Wide;

struct Pair { Word low, high; };
inline Wide Join(Pair a) { return (Wide(a.high) << 64) | a.low; }
inline Pair Split(Wide a) { return {Word(a), Word(a >> 64)}; }

inline int Bits(Wide a)
{
    return Word(a >> 64) ? 128 - std::countl_zero(Word(a >> 64)) : 64 - std::countl_zero(Word(a));
}

class Montgomery {
    Pair m_n;
    Word m_inverse; // -n^-1 mod 2^64

public:
    explicit Montgomery(Wide n) : m_n(Split(n)), m_inverse(1)
    {
        for (int i = 0; i < 6; ++i) m_inverse *= 2 - m_n.low * m_inverse; // Newton: 1, 2, 4 ... 64 exact bits
        m_inverse = 0 - m_inverse;
    }
    Wide Modulus() const { return Join(m_n); }
    // a * b / 2^128 mod n, for a and b below n.
    Wide Product(Wide a, Wide b) const
    {
        const Pair x = Split(a), y = Split(b);
        const Word by[2]{y.low, y.high};
        Word t0{0}, t1{0}, t2{0};
        for (const Word w : by) {
            Wide sum = Wide(x.low) * w + t0;
            const Word s0 = Word(sum);
            sum = Wide(x.high) * w + t1 + Word(sum >> 64);
            const Word s1 = Word(sum);
            sum = Wide(t2) + Word(sum >> 64);
            const Word s2 = Word(sum), s3 = Word(sum >> 64);
            const Word q = s0 * m_inverse;
            sum = Wide(q) * m_n.low + s0;
            sum = Wide(q) * m_n.high + s1 + Word(sum >> 64);
            t0 = Word(sum);
            sum = Wide(s2) + Word(sum >> 64);
            t1 = Word(sum);
            t2 = s3 + Word(sum >> 64);
        }
        const Wide value = Join({t0, t1});
        return t2 || value >= Modulus() ? value - Modulus() : value;
    }
    Wide Twice(Wide a) const
    {
        const Wide n = Modulus();
        return a >= n - a ? a - (n - a) : a + a;
    }
    // a * 2^128 mod n, by doublings from the top bit of a: the bases of the tests are small.
    Wide Enter(Wide a) const
    {
        const Wide n = Modulus(), one = (Wide(0) - n) % n;
        Wide value = 0;
        for (int bit = Bits(a); bit-- > 0;) {
            value = Twice(value);
            if ((a >> bit) & 1) value = value >= n - one ? value - (n - one) : value + one;
        }
        return value;
    }
    Wide Leave(Wide a) const { return Product(a, 1); }
};

// The strong test of several odd numbers above 2, all of the same length, each to its own base below it: does it FAIL?
// The powers run side by side: a product waits for the previous one of its own lane only, so a processor works on
// several at once. The exponent n - 1 is read from its top bit. Once its trailing zeros are reached, the values met are
// those of the strong test: 1 or -1 at the odd part, -1 later.
template <std::size_t Lanes>
inline std::array<bool, Lanes> StrongTestFails(const std::array<Wide, Lanes>& numbers, const std::array<Wide, Lanes>& bases)
{
    struct Lane {
        Word low, high;      // the value, in Montgomery form, not always reduced
        Word n0, n1, inverse;
        Word p0, p1;         // n - 1
        Word base;
        int zeros;
    };
    std::array<Lane, Lanes> lanes;
    std::array<bool, Lanes> fails;
    fails.fill(true);
    int first = 0, zeros = 0;
    bool small = true;
    for (std::size_t i = 0; i < Lanes; ++i) small = small && Bits(numbers[i]) <= 114 && bases[i] < 64;
    if (!small) {
        for (std::size_t i = 0; i < Lanes; ++i) {
            const Montgomery ring{numbers[i]};
            const Wide n = numbers[i], power = n - 1, one = (Wide(0) - n) % n, start = ring.Enter(bases[i]);
            const int trailing = Word(power) ? std::countr_zero(Word(power)) : 64 + std::countr_zero(Word(power >> 64));
            Wide value = start;
            for (int bit = Bits(power) - 1; bit > 0; --bit) {
                if (bit <= trailing && (value == n - one || (bit == trailing && value == one))) fails[i] = false;
                value = ring.Product(value, value);
                if ((power >> (bit - 1)) & 1) value = ring.Product(value, start);
            }
        }
        return fails;
    }
    for (std::size_t i = 0; i < Lanes; ++i) {
        auto& lane = lanes[i];
        const Wide n = numbers[i], start = ((Wide(0) - n) % n) * bases[i];
        lane.low = Word(start); lane.high = Word(start >> 64);
        lane.n0 = Word(n); lane.n1 = Word(n >> 64);
        Word inverse = (3 * lane.n0) ^ 2;  // five exact bits, then 10, 20, 40, 80
        for (int k = 0; k < 4; ++k) inverse *= 2 - lane.n0 * inverse;
        lane.inverse = 0 - inverse;
        lane.p0 = lane.n0 - 1; lane.p1 = lane.n1;  // n is odd
        lane.base = Word(bases[i]);
        lane.zeros = lane.p0 ? std::countr_zero(lane.p0) : 64 + std::countr_zero(lane.p1);
        zeros = std::max(zeros, lane.zeros);
        first = std::max(first, Bits(n - 1) - 1);
    }
    // value * value / 2^128 mod n, then times the base where the exponent has a bit. With n below 2^114, a base below 64
    // and a value below 126 n, the square is below n * 2^128: the result is below 2 n, and below 126 n once multiplied.
    // Nothing is reduced on the way.
    const auto step = [](Lane& lane, int bit) {
        const Wide square = Wide(lane.low) * lane.low, cross = (Wide(lane.low) * lane.high) << 1;
        Word q = Word(square) * lane.inverse;
        Wide sum = Wide(q) * lane.n0 + Word(square);
        sum = Wide(q) * lane.n1 + cross + Word(square >> 64) + Word(sum >> 64);
        q = Word(sum) * lane.inverse;
        const Wide last = Wide(q) * lane.n0 + Word(sum);
        const Wide value = Wide(q) * lane.n1 + Wide(lane.high) * lane.high + Word(sum >> 64) + Word(last >> 64);
        const Word set = (bit >= 64 ? lane.p1 >> (bit - 64) : lane.p0 >> bit) & 1;
        const Word factor = 1 + (lane.base - 1) * set;
        const Wide low = Wide(Word(value)) * factor;
        lane.low = Word(low);
        lane.high = Word(value >> 64) * factor + Word(low >> 64);
    };
    int bit = first;
    for (; bit > zeros; --bit)
        for (auto& lane : lanes) step(lane, bit - 1);
    for (; bit > 0; --bit)
        for (std::size_t i = 0; i < Lanes; ++i) {
            auto& lane = lanes[i];
            if (bit <= lane.zeros) {
                const Wide n = numbers[i], one = (Wide(0) - n) % n, value = Join({lane.low, lane.high}) % n;
                if (value == n - one || (bit == lane.zeros && value == one)) fails[i] = false;
            }
            step(lane, bit - 1);
        }
    return fails;
}
inline bool StrongTestFails(Wide number, Wide base)
{
    return StrongTestFails<1>(std::array{number}, std::array{base})[0];
}

// The numbers among first, first + 1, ... that certainly fail the strong test to the base 2, found without a power.
// An odd n passes it only if 2^(n-1) = 1 modulo n, hence modulo each prime p that divides n, hence only if the order of
// 2 modulo p divides n - 1. A number left unmarked is not judged here, and the marks of even numbers mean nothing. The
// primes start above 37, the largest divisor a proof names by default.
inline std::vector<bool> CertainBaseTwoFailures(Wide first, std::size_t count)
{
    // The rest of a 128-bit number modulo a small one, from its eight 16-bit digits.
    struct Rest {
        std::uint32_t modulus;
        Word inverse;
        std::array<std::uint32_t, 8> powers;  // 2^(16 k)
        explicit Rest(std::uint32_t m) : modulus(m), inverse(~Word{0} / m + 1)
        {
            Word power = 1 % m;
            for (auto& item : powers) { item = std::uint32_t(power); power = (power << 16) % m; }
        }
        std::uint32_t Of(Wide value) const
        {
            std::uint32_t sum = 0;  // below 8 * 2^16 * 2^11 = 2^30
            for (std::size_t k = 0; k < powers.size(); ++k) sum += std::uint32_t(value >> (16 * k) & 0xffff) * powers[k];
            return std::uint32_t(Wide(inverse * sum) * modulus >> 64);
        }
    };
    struct OrderedPrime { Rest prime, order; };
    static const auto primes = [] {
        std::vector<OrderedPrime> found;
        for (std::uint32_t p = 41; p < 2048; p += 2) {
            bool prime = true;
            for (std::uint32_t d = 3; d * d <= p; d += 2) prime = prime && p % d != 0;
            if (!prime) continue;
            std::uint32_t order = 1;
            for (std::uint32_t power = 2; power != 1; power = power * 2 % p) ++order;
            found.push_back({Rest{p}, Rest{order}});
        }
        return found;
    }();
    std::vector<bool> fails(count, false);
    for (const auto& [prime, order] : primes) {
        const auto rest = prime.Of(first);
        std::size_t i = rest ? prime.modulus - rest : 0;
        if (i >= count) continue;
        for (const auto before = order.Of(first - 1); i < count; i += prime.modulus)
            if ((before + i) % order.modulus != 0) fails[i] = true;
    }
    return fails;
}

inline bool Fits(const boost::multiprecision::cpp_int& value)
{
    return value >= 0 && (value == 0 || boost::multiprecision::msb(value) < 128);
}
} // namespace fixed_modular

inline boost::multiprecision::cpp_int PowerModulo(const boost::multiprecision::cpp_int& base,
    const boost::multiprecision::cpp_int& exponent, const boost::multiprecision::cpp_int& modulus)
{
    using namespace fixed_modular;
    if (modulus < 3 || (modulus & 1) == 0 || !Fits(modulus) || !Fits(base) || !Fits(exponent) || exponent < 1)
        return boost::multiprecision::powm(base, exponent, modulus);
    const Montgomery ring{modulus.convert_to<Wide>()};
    const Wide start = ring.Enter(base.convert_to<Wide>()), power = exponent.convert_to<Wide>();
    const bool two = base == 2;
    Wide value = start;
    for (int bit = Bits(power) - 1; bit-- > 0;) {
        value = ring.Product(value, value);
        if ((power >> bit) & 1) value = two ? ring.Twice(value) : ring.Product(value, start);
    }
    return boost::multiprecision::cpp_int{ring.Leave(value)};
}
} // namespace pgn::core
