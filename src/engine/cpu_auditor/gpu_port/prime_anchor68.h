#pragma once

#include <bit>
#include <cstdint>
#include <initializer_list>

namespace pgn_cpu_shared {

#if defined(__SIZEOF_INT128__)
// The caller supplies an odd 68-bit modulus with low word different from 1.
// Residues have at most four high bits. With R = 2^64, two Montgomery
// cancellations remove the low two limbs of the exact product.
class PrimeAnchor68 {
    using Wide = unsigned __int128;
    using Word = uint64_t;

    const Word low_;
    const Word high_;
    const Wide modulus_;
    const Word negativeInverse_;
    const Wide one_;
    const Wide minusOne_;

    static Word negativeInverse(Word n)
    {
        Word inverse = 1;
        for (int bits = 1; bits < 64; bits *= 2)
            inverse *= Word(2) - n * inverse;
        return Word(0) - inverse;
    }

    Wide multiply(Wide x, Wide y) const
    {
        const Word xLow = Word(x), yLow = Word(y);
        const Word xHigh = Word(x >> 64), yHigh = Word(y >> 64);
        const Wide low = Wide(xLow) * yLow;
        const Wide middle = Wide(xLow) * yHigh + Wide(xHigh) * yLow + (low >> 64);
        const Wide upper = Wide(xHigh) * yHigh + (middle >> 64);

        const Word first = Word(low) * negativeInverse_;
        const Wide carry0 = (Wide(Word(low)) + Wide(first) * low_) >> 64;
        const Wide next = Wide(Word(middle)) + Wide(first) * high_ + carry0;
        const Word second = Word(next) * negativeInverse_;
        const Wide carry1 = (Wide(Word(next)) + Wide(second) * low_) >> 64;
        const Wide result = upper + (next >> 64) + Wide(second) * high_ + carry1;
        return result >= modulus_ ? result - modulus_ : result;
    }

public:
    PrimeAnchor68(Word low, uint32_t high)
        : low_(low), high_(high), modulus_((Wide(high) << 64) | low),
          negativeInverse_(negativeInverse(low)), one_((Wide(0) - modulus_) % modulus_),
          minusOne_(modulus_ - one_)
    {
    }

    bool isPrime() const
    {
        const int rounds = std::countr_zero(low_ - 1);
        const Wide odd = (modulus_ - 1) >> rounds;
        const Word high = Word(odd >> 64);
        const int highestBit = high ? 63 + int(std::bit_width(high))
                                    : int(std::bit_width(Word(odd))) - 1;

        // Same deterministic witnesses as pgn_mr96::prime12 in this domain.
        for (const unsigned base : {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41}) {
            const Wide power = (one_ * base) % modulus_;
            Wide value = power;
            for (int bit = highestBit - 1; bit >= 0; --bit) {
                value = multiply(value, value);
                if ((odd >> bit) & 1) value = multiply(value, power);
            }
            if (value == one_ || value == minusOne_) continue;

            bool witnessed = false;
            for (int round = 1; round < rounds; ++round) {
                value = multiply(value, value);
                if (value == minusOne_) {
                    witnessed = true;
                    break;
                }
            }
            if (!witnessed) return false;
        }
        return true;
    }
};
#endif

}
