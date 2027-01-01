// Copyright (c) 2026 The PGN developers. MIT.
// Blocks on the wire, compressed: what goes in comes out, and nothing else is accepted.
#include <pgn/packed_block.h>

#include <cstdio>
#include <cstdlib>
#include <random>

namespace {
int checks{0};
void Need(bool ok, const char* why)
{
    ++checks;
    if (!ok) { std::fprintf(stderr, "FAIL packed block: %s (check %d)\n", why, checks); std::exit(1); }
}
}

int main()
{
    using namespace pgn::packed;
    constexpr size_t limit{2000000};
    std::mt19937_64 random{20270101};
    for (const size_t size : {SMALLEST, size_t{2049}, size_t{95203}, size_t{439400}, limit}) {
        std::vector<unsigned char> block(size);
        for (auto& byte : block) byte = "0123456789abcdef"[random() % 16];
        const auto wire = Pack(block, limit);
        Need(wire && wire->size() < size * 7 / 10, "packed smaller");
        const auto back = Unpack(*wire, limit);
        Need(back && *back == block, "the same bytes come back");
        Need(!Unpack(*wire, size - 1), "a block beyond the limit");
        auto wrong = *wire;
        wrong.push_back(0);
        Need(!Unpack(wrong, limit), "a byte after the end");
        wrong = *wire; wrong.pop_back();
        Need(!Unpack(wrong, limit), "a byte missing");
        wrong = *wire; wrong[0] = 2;
        Need(!Unpack(wrong, limit), "another version");
        for (const int delta : {-1, 1}) {
            wrong = *wire;
            const size_t stated = size + delta;
            for (size_t i{0}; i < 4; ++i) wrong[1 + i] = static_cast<unsigned char>(stated >> (8 * i));
            Need(!Unpack(wrong, limit + 1), "a wrong size");
        }
        for (int i{0}; i < 200; ++i) {
            wrong = *wire;
            wrong[HEADER + random() % (wrong.size() - HEADER)] ^= static_cast<unsigned char>(1 + random() % 255);
            const auto got = Unpack(wrong, limit);
            Need(!got || *got == block, "a damaged message gives other bytes");
        }
    }
    for (int i{0}; i < 20000; ++i) {
        std::vector<unsigned char> noise(random() % 300);
        for (auto& byte : noise) byte = static_cast<unsigned char>(random());
        if (!noise.empty()) noise[0] = VERSION;
        if (noise.size() > 4) { noise[3] %= 31; noise[4] = 0; }
        Need(!Unpack(noise, limit), "noise");
    }
    std::vector<unsigned char> dense(100000);
    for (auto& byte : dense) byte = static_cast<unsigned char>(random());
    Need(!Pack(dense, limit), "what does not shrink goes as it is");
    Need(!Pack(std::vector<unsigned char>(SMALLEST - 1), limit) && !Pack(std::vector<unsigned char>(limit + 1), limit), "the two ends");
    // Two million zeros in a few hundred bytes: read within the limit, never beyond.
    const auto zeros = Pack(std::vector<unsigned char>(limit), limit);
    Need(zeros && zeros->size() < 20000 && Unpack(*zeros, limit)->size() == limit && !Unpack(*zeros, limit - 1), "a bomb stays within the limit");
    std::printf("PASS packed block: %d checks\n", checks);
}
