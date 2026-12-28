#include "opencl_cpu_compat.h"
#include "../src/engine/prime_gap_opencl/opencl_runtime.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>

using Wide = unsigned __int128;

static Wide multiply(Wide a, Wide b, Wide n) {
    Wide result = 0;
    while (b) {
        if (b & 1u)
            result = (result + a) % n;
        a = (a + a) % n;
        b >>= 1u;
    }
    return result;
}

static bool euler(Wide n) {
    Wide exponent = n >> 1u, value = 1u, base = 2u;
    while (exponent) {
        if (exponent & 1u)
            value = multiply(value, base, n);
        base = multiply(base, base, n);
        exponent >>= 1u;
    }
    return value == ((n & 7u) == 1 || (n & 7u) == 7 ? 1u : n - 1u);
}

template <typename Number>
static Number words(Wide value) {
    return {{uint32_t(value), uint32_t(value >> 32u), uint32_t(value >> 64u)}};
}

template <typename Number, typename Convert, typename Square>
static void checkSquare(Wide value, Wide n, unsigned bits, Convert convert, Square square) {
    const Number operand = convert(words<Number>(value));
    const Number modulus = convert(words<Number>(n));
    uint32_t inverse = 1;
    for (unsigned i = 0; i < 5; ++i)
        inverse *= 2u - modulus.word[0] * inverse;
    const auto result = square(operand, modulus, 0u - inverse);
    const auto reconstructed = (Wide(result.word[2]) << (2u * bits)) |
                               (Wide(result.word[1]) << bits) | result.word[0];
    if (reconstructed >= n || multiply(reconstructed, (Wide(1) << (3u * bits)) % n, n) !=
                                  multiply(value, value, n))
        throw std::runtime_error("Montgomery square differs from the integer oracle");
}

static uint64_t next(uint64_t &seed) {
    seed ^= seed << 13u;
    seed ^= seed >> 7u;
    seed ^= seed << 17u;
    return seed;
}

static void checkModulus(Wide n, uint64_t &seed) {
    const bool expected = euler(n);
    if (pgn_cpu::pgn_euler(words<pgn_cpu::PgnNumber>(n)) != expected ||
        pgn_cpu24::pgn_euler(words<pgn_cpu24::PgnNumber>(n)) != expected)
        throw std::runtime_error("Euler-Jacobi differs from the integer oracle");
    const Wide high = next(seed), low = next(seed);
    const std::array<Wide, 5> operands{0, 1, n / 2u, n - 1u, ((high << 64u) | low) % n};
    for (const auto a : operands) {
        checkSquare<pgn_cpu::PgnNumber>(a, n, 32, pgn_cpu::pgn_radix_number, pgn_cpu::pgn_square);
        checkSquare<pgn_cpu24::PgnNumber>(a, n, 24, pgn_cpu24::pgn_radix_number, pgn_cpu24::pgn_square);
        const auto n32 = words<pgn_cpu::PgnNumber>(n);
        const auto n24 = pgn_cpu24::pgn_radix_number(words<pgn_cpu24::PgnNumber>(n));
        const auto a24 = pgn_cpu24::pgn_radix_number(words<pgn_cpu24::PgnNumber>(a));
        for (const unsigned shift : {0u, 1u, 14u, 15u, 65u}) {
            const Wide expected = multiply(a, (Wide(1) << shift) % n, n);
            const auto v32 = pgn_cpu::pgn_power_shift(words<pgn_cpu::PgnNumber>(a), n32, shift,
                                                      1.0f / pgn_cpu::pgn_upper(n32));
            const auto v24 = pgn_cpu24::pgn_power_shift(a24, n24, shift, 1.0f / pgn_cpu24::pgn_upper(n24));
            if (!pgn_cpu::pgn_equal(v32, words<pgn_cpu::PgnNumber>(expected)) ||
                !pgn_cpu24::pgn_equal(v24, pgn_cpu24::pgn_radix_number(words<pgn_cpu24::PgnNumber>(expected))))
                throw std::runtime_error("Power-of-two shift differs from the integer oracle");
        }
    }
}

static void checkSieveRoots() {
    for (const uint32_t p : {53u, 257u, 4093u, 20011u, 65521u, 65537u, 79999u}) {
        const uint32_t reciprocal = uint32_t((uint64_t(1) << 32u) / p);
        const uint32_t radix = 0u - p * reciprocal;
        for (const Wide n : {(Wide(1) << 67u) + 60071u, (Wide(1) << 71u) - (Wide(1) << 40u)}) {
            uint32_t seed = pgn_cpu::pgn_root(words<pgn_cpu::PgnNumber>(n), p, reciprocal);
            for (unsigned bank = 0; bank < 16; ++bank) {
                for (const uint32_t offset : {0u, 420u, 573300u, UINT32_MAX - 419u, UINT32_MAX}) {
                    const Wide value = n + (Wide(bank) << 32u) + offset;
                    if (pgn_cpu::pgn_seeded_root(seed, offset, p, reciprocal) != value % p)
                        throw std::runtime_error("Sieve seed differs from the integer oracle");
                }
                seed += radix;
                if (seed >= p)
                    seed -= p;
            }
        }
    }
}

void checkIdentities() {
    const auto card = [](const char* uuid, const char* pci) {
        pgn_opencl::Device device{};
        device.uuid = uuid;
        device.pci_bus = pci;
        return device;
    };
    // Two cards of one address, then three of one UUID and an address each; the last one is alone.
    std::vector<pgn_opencl::Device> cards{card("", "0000:02:00.0"), card("a", "0000:03:00.0"), card("", "0000:02:00.0"),
                                          card("a", "0000:04:00.0"), card("a", "0000:05:00.0"), card("b", ""), card("", "")};
    pgn_opencl::drop_shared_identities(cards.begin(), cards.end());
    const char* wanted[][2] = {{"", ""}, {"", "0000:03:00.0"}, {"", ""}, {"", "0000:04:00.0"}, {"", "0000:05:00.0"}, {"b", ""}, {"", ""}};
    for (std::size_t i = 0; i < cards.size(); ++i)
        if (cards[i].uuid != wanted[i][0] || cards[i].pci_bus != wanted[i][1])
            throw std::runtime_error("An identity shared by two cards still names one");
}

int main() {
    checkIdentities();
    checkSieveRoots();
    uint64_t seed = 0x7be21fca41035ac9ull;
    for (unsigned exponent = 66; exponent <= 70; ++exponent) {
        const Wide boundary = Wide(1) << exponent;
        for (const Wide distance : {Wide(1), Wide(3), Wide(255), (Wide(1) << 24u) - 1u,
                                    (Wide(1) << 32u) - 1u, (Wide(1) << 64u) - 1u}) {
            checkModulus(boundary - distance, seed);
            checkModulus(boundary + distance, seed);
        }
        for (unsigned i = 0; i < 128; ++i) {
            const Wide high = next(seed), low = next(seed);
            checkModulus(boundary | (((high << 64u) | low) & (boundary - 1u)) | 1u, seed);
        }
    }
    for (const Wide distance : {Wide(1), Wide(3), (Wide(1) << 32u) - 1u})
        checkModulus((Wide(1) << 71u) - distance, seed);
    std::cout << "CPU oracle: 703 moduli, 7030 squares, 35150 shifts and 1406 Euler-Jacobi comparisons passed\n";
    std::cout << "CPU oracle: 1120 sieve seed comparisons passed\n";
}
