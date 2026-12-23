// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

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
    Wide Enter(Wide a) const
    {
        Wide value = a % Modulus();
        for (int i = 0; i < 128; ++i) value = Twice(value);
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
    if (modulus < 3 || (modulus & 1) == 0 || !Fits(modulus) || !Fits(base) || exponent < 1)
        return boost::multiprecision::powm(base, exponent, modulus);
    const Montgomery ring{modulus.convert_to<Wide>()};
    const Wide start = ring.Enter(base.convert_to<Wide>());
    Wide value = start;
    for (auto bit = boost::multiprecision::msb(exponent); bit-- > 0;) {
        value = ring.Product(value, value);
        if (boost::multiprecision::bit_test(exponent, bit)) value = ring.Product(value, start);
    }
    return boost::multiprecision::cpp_int{ring.Leave(value)};
}
} // namespace pgn::core
