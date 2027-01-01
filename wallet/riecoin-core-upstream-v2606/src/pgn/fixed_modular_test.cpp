// Copyright (c) 2026 The PGN developers. MIT.
#include "fixed_modular.h"
#include "gap_verification.h"
#include <cstdio>
#include <cstdlib>
#include <random>

using pgn::core::Integer;
using pgn::core::fixed_modular::Wide;

// The strong test as the chain always did it, on arbitrary-size integers: the reference of every fixed-size version.
bool PlainFails(const Integer& n, const Integer& base)
{
    Integer odd = n - 1;
    unsigned twos = 0;
    while ((odd & 1) == 0) { odd >>= 1; ++twos; }
    Integer residue = boost::multiprecision::powm(base, odd, n);
    if (residue == 1 || residue == n - 1) return false;
    for (unsigned i = 1; i < twos; ++i) {
        residue = residue * residue % n;
        if (residue == n - 1) return false;
        if (residue == 1) return true;
    }
    return true;
}

void Fail(const char* what, const Integer& n)
{
    std::printf("%s: %s\n", what, n.str().c_str());
    std::exit(1);
}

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
    using namespace pgn::core;
    std::size_t strong{0}, certain{0}, passed{0};
    // Every odd number up to a bound: it holds the strong pseudoprimes to the base 2 that are products of small primes.
    for (std::uint64_t n = 41; n < 1500000; n += 2) {
        const bool plain = PlainFails(n, 2);
        if (fixed_modular::StrongTestFails(n, 2) != plain) Fail("strong test to the base 2", n);
        const bool marked = fixed_modular::CertainBaseTwoFailures(n, 1)[0];
        if (marked && !plain) Fail("marked as failing, and passes", n);
        ++strong; certain += marked; passed += !plain;
    }
    // Any size up to 128 bits, any base, one at a time and four side by side, with many trailing zeros in n - 1.
    for (unsigned bits = 8; bits <= 128; ++bits)
        for (int i = 0; i < 100; ++i) {
            std::array<Wide, 4> group;
            std::array<bool, 4> plain;
            const Integer base = i % 2 ? 2 : 3 + i;  // 64 and more take the reduced products
            std::array<Wide, 4> same;
            same.fill(base.convert_to<Wide>());
            for (std::size_t k = 0; k < group.size(); ++k) {
                Integer n = number(bits) | (Integer{1} << (bits - 1)) | 1;
                if (i % 3 == 0) n = ((n >> (bits / 2)) << (bits / 2)) | 1;
                group[k] = n.convert_to<Wide>();
                plain[k] = PlainFails(n, base);
                if (fixed_modular::StrongTestFails(group[k], base.convert_to<Wide>()) != plain[k]) Fail("strong test", n);
            }
            if (fixed_modular::StrongTestFails<4>(group, same) != plain) Fail("four strong tests", Integer{group[0]});
            strong += 8;
        }
    // Around the numbers the chain searches: the marks of a whole stretch are those of each number.
    for (int i = 0; i < 40; ++i) {
        const Integer first = Integer{148} * 1000000000000000000ULL + number(64);
        const auto marks = fixed_modular::CertainBaseTwoFailures(first.convert_to<Wide>(), 1500);
        for (std::size_t k = 0; k < marks.size(); ++k)
            if (marks[k] && ((first + k) & 1) != 0) {
                if (!PlainFails(first + k, 2)) Fail("marked as failing, and passes", first + k);
                ++certain;
            }
    }
    std::printf("strong tests: %zu equal, %zu passed, %zu failures certain without a power\n", strong, passed, certain);
    std::printf("fixed-modular: %zu equal powers\n", checked);
}
