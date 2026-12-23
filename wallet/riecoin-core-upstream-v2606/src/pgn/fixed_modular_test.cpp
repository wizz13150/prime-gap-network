// Copyright (c) 2026 The PGN developers. MIT.
#include "fixed_modular.h"
#include "gap_verification.h"
#include <cstdio>
#include <cstdlib>
#include <random>

using pgn::core::Integer;
int main()
{
    std::mt19937_64 random{20261223};
    const auto number = [&](unsigned bits) {
        Integer value = (Integer{random()} << 64) | random();
        value &= (Integer{1} << bits) - 1;
        return value;
    };
    std::size_t checked{0};
    const auto same = [&](const Integer& base, const Integer& exponent, const Integer& modulus) {
        if (pgn::core::PowerModulo(base, exponent, modulus) != boost::multiprecision::powm(base, exponent, modulus)) {
            std::printf("different: %s ^ %s mod %s\n", base.str().c_str(), exponent.str().c_str(), modulus.str().c_str());
            std::exit(1);
        }
        ++checked;
    };
    for (unsigned bits = 2; bits <= 128; ++bits)
        for (int i = 0; i < 400; ++i) {
            const Integer modulus = number(bits) | 1 | (Integer{1} << (bits - 1));
            same(number(i % 2 ? bits : 128), number(1 + i % 128) + 1, modulus);
            same(modulus - 1, modulus - 1, modulus);
            same(2, number(128) + 1, modulus);
            same(i % 41, number(bits) + 1, modulus);
        }
    const Integer top = (Integer{1} << 128) - 1;
    for (int k = 0; k < 400; k += 2) {  // the largest moduli, where a carry leaves the two words
        same(top - k - 1, top - k - 2, top - k);
        same(2, top - k - 1, top - k);
        same(top, top, top - k);
    }
    same(5, 7, 12);                    // even, tiny and larger moduli keep the former path
    same(5, 7, 1);
    same(3, (Integer{1} << 200) + 5, (Integer{1} << 130) + 3);
    same(3, (Integer{1} << 200) + 5, 1000003);
    std::printf("fixed-modular: %zu equal powers\n", checked);
}
