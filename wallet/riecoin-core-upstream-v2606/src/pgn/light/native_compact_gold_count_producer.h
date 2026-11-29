// MIT. Create compact count evidence from one 100-centile computation.
#pragma once

#include <blst.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace pgn::core::count_producer {

inline constexpr size_t Centiles = 100;
inline constexpr size_t Samples = 8;
using Counts = std::array<uint64_t, Centiles>;
using Indices = std::array<unsigned, Samples>;
using Point = std::array<unsigned char, 48>;
using Blind = std::array<unsigned char, 32>;
using Field = blst_fr;
using Polynomial = std::vector<Field>;

inline Field scalar(uint64_t n)
{
    Field result{};
    const uint64_t limbs[4]{n, 0, 0, 0};
    blst_fr_from_uint64(&result, limbs);
    return result;
}

inline Field plus(Field a, const Field& b) { blst_fr_add(&a, &a, &b); return a; }
inline Field minus(Field a, const Field& b) { blst_fr_sub(&a, &a, &b); return a; }
inline Field times(Field a, const Field& b) { blst_fr_mul(&a, &a, &b); return a; }

inline Polynomial vanishes_at(std::span<const unsigned> indices)
{
    Polynomial result{scalar(1)};
    for (unsigned i : indices) {
        const auto x = scalar(i);
        Polynomial next(result.size() + 1);
        for (size_t j = 0; j < result.size(); ++j) {
            next[j] = minus(next[j], times(x, result[j]));
            next[j + 1] = plus(next[j + 1], result[j]);
        }
        result = std::move(next);
    }
    return result;
}

inline Polynomial quotient(Polynomial numerator, const Polynomial& monic)
{
    Polynomial result(numerator.size() - monic.size() + 1);
    for (size_t shift = result.size(); shift-- > 0;) {
        const auto term = numerator[shift + monic.size() - 1];
        result[shift] = term;
        for (size_t j = 0; j < monic.size(); ++j)
            numerator[shift + j] = minus(numerator[shift + j], times(term, monic[j]));
    }
    return result;
}

struct CentileBasis {
    Polynomial divisor;
    std::array<Polynomial, Centiles> terms;

    CentileBasis()
    {
        std::array<unsigned, Centiles> indices{};
        for (size_t i = 0; i < Centiles; ++i) indices[i] = static_cast<unsigned>(i);
        divisor = vanishes_at(indices);
        for (size_t i = 0; i < Centiles; ++i) {
            const auto x = scalar(i);
            auto term = quotient(divisor, {minus(Field{}, x), scalar(1)});
            Field at_x{};
            for (auto it = term.rbegin(); it != term.rend(); ++it)
                at_x = plus(times(at_x, x), *it);
            Field inverse{};
            blst_fr_inverse(&inverse, &at_x);
            for (auto& coefficient : term) coefficient = times(coefficient, inverse);
            terms[i] = std::move(term);
        }
    }
};

inline std::optional<Polynomial> committed_polynomial(const Counts& counts, const Blind& blind)
{
    blst_scalar secret{};
    if (!blst_scalar_from_be_bytes(&secret, blind.data(), blind.size())) return {};
    Field hiding{};
    blst_fr_from_scalar(&hiding, &secret);
    static const CentileBasis basis;
    auto polynomial = basis.divisor;
    for (auto& coefficient : polynomial) coefficient = times(coefficient, hiding);
    for (size_t i = 0; i < Centiles; ++i) {
        if (!counts[i]) continue;
        const auto count = scalar(counts[i]);
        for (size_t j = 0; j < Centiles; ++j)
            polynomial[j] = plus(polynomial[j], times(basis.terms[i][j], count));
    }
    return polynomial;
}

// The parameters have been authenticated against the network's fixed setup.
inline std::optional<Point> commit(std::span<const blst_p1_affine, Centiles + 1> setup,
    const Polynomial& polynomial)
{
    const size_t n = polynomial.size();
    if (n < 2 || n > setup.size()) return {};
    std::vector<blst_scalar> scalars(n);
    std::vector<const unsigned char*> factors(n);
    std::vector<const blst_p1_affine*> points(n);
    for (size_t i = 0; i < n; ++i) {
        blst_scalar_from_fr(&scalars[i], &polynomial[i]);
        factors[i] = scalars[i].b;
        points[i] = &setup[i];
    }
    std::vector<limb_t> scratch((blst_p1s_mult_pippenger_scratch_sizeof(n) + sizeof(limb_t) - 1)
                               / sizeof(limb_t));
    blst_p1 result{};
    blst_p1s_mult_pippenger(&result, points.data(), n, factors.data(), 255, scratch.data());
    if (blst_p1_is_inf(&result)) return {};
    Point encoded{};
    blst_p1_compress(encoded.data(), &result);
    return encoded;
}

inline std::optional<Point> open(std::span<const blst_p1_affine, Centiles + 1> setup,
    const Polynomial& polynomial, const Indices& indices)
{
    if (polynomial.size() != Centiles + 1) return {};
    std::array<bool, Centiles> seen{};
    for (unsigned index : indices) {
        if (index >= Centiles || seen[index]) return {};
        seen[index] = true;
    }
    // The remainder of this division equals the sampled interpolation.
    return commit(setup, quotient(polynomial, vanishes_at(indices)));
}

} // namespace pgn::core::count_producer
