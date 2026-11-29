// MIT. Local count proof builder. A work process supplies one complete input.
#include "native_compact_gold_count_producer.h"
#include "native_compact_gold_count_setup.h"

#include <charconv>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {
namespace producer = pgn::core::count_producer;

template <size_t Size>
bool ReadHex(std::string_view text, std::array<unsigned char, Size>& result)
{
    if (text.size() != Size * 2) return false;
    for (size_t i = 0; i < Size; ++i) {
        const auto part = text.substr(2 * i, 2);
        unsigned byte{};
        const auto result_parse = std::from_chars(part.data(), part.data() + part.size(), byte, 16);
        if (result_parse.ec != std::errc{} || result_parse.ptr != part.data() + part.size()) return false;
        result[i] = static_cast<unsigned char>(byte);
    }
    return true;
}

template <class Integer>
bool ReadNumber(std::istream& input, Integer& value)
{
    std::string field;
    if (!(input >> field) || (field.size() > 1 && field.front() == '0')) return false;
    const auto parsed = std::from_chars(field.data(), field.data() + field.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == field.data() + field.size();
}

void WriteHex(std::span<const unsigned char> bytes)
{
    constexpr std::string_view digits{"0123456789abcdef"};
    for (const auto byte : bytes) {
        std::cout.put(digits[byte >> 4]);
        std::cout.put(digits[byte & 15]);
    }
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 2) return 2;
    const std::string_view operation(argv[1]);
    if (operation != "commit" && operation != "open") return 2;
    std::array<char, 8193> raw{};
    std::cin.read(raw.data(), raw.size());
    if (std::cin.gcount() == static_cast<std::streamsize>(raw.size()) || std::cin.bad()) return 2;
    std::istringstream input(std::string(raw.data(), std::cin.gcount()));
    producer::Blind blind{};
    producer::Counts counts{};
    producer::Indices samples{};
    std::string encoded;
    if (!(input >> encoded) || !ReadHex(encoded, blind)) return 2;
    for (auto& count : counts)
        if (!ReadNumber(input, count)) return 2;
    if (operation == "open") {
        for (auto& sample : samples)
            if (!ReadNumber(input, sample)) return 2;
    }
    if (input >> encoded) return 2;

    std::array<blst_p1_affine, producer::Centiles + 1> setup{};
    static_assert(producer::CountSetupPoints.size() == setup.size());
    for (size_t i = 0; i < setup.size(); ++i) {
        producer::Point compressed{};
        if (!ReadHex(producer::CountSetupPoints[i], compressed) ||
            blst_p1_uncompress(&setup[i], compressed.data()) != BLST_SUCCESS ||
            !blst_p1_affine_in_g1(&setup[i]) || blst_p1_affine_is_inf(&setup[i])) return 3;
    }

    const auto polynomial = producer::committed_polynomial(counts, blind);
    if (!polynomial) return 2;
    const auto commitment = producer::commit(setup, *polynomial);
    if (!commitment) return 3;
    if (operation == "commit") {
        WriteHex(*commitment);
    } else {
        const auto proof = producer::open(setup, *polynomial, samples);
        if (!proof) return 2;
        std::cout << "4b";
        WriteHex(*commitment);
        WriteHex(*proof);
        for (const auto sample : samples) {
            std::array<unsigned char, 8> little_endian{};
            for (size_t i = 0; i < little_endian.size(); ++i)
                little_endian[i] = static_cast<unsigned char>(counts[sample] >> (i * 8));
            WriteHex(little_endian);
        }
    }
    std::cout << '\n';
    return std::cout ? 0 : 3;
}
