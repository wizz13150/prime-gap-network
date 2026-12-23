// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <bit>
#include <boost/multiprecision/cpp_int.hpp>
#include <cstdint>
#include <optional>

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
