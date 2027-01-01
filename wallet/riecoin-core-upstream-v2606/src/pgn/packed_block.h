// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <zlib.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// A block of the history on the wire, compressed: the same bytes as in a "block" message, in about 40 % of the room over
// the whole chain. Only a peer that offered to read it receives it, and what comes out is judged as any block.
namespace pgn::packed {

inline constexpr unsigned char VERSION{1};
inline constexpr size_t HEADER{5};       // version, then the exact size of the block, little endian
inline constexpr size_t SMALLEST{2048};  // a smaller block goes as it is

inline std::optional<std::vector<unsigned char>> Pack(std::span<const unsigned char> block, size_t limit)
{
    if (block.size() < SMALLEST || block.size() > limit) return {};
    uLongf room = compressBound(block.size());
    std::vector<unsigned char> out(HEADER + room);
    if (compress2(out.data() + HEADER, &room, block.data(), block.size(), Z_BEST_SPEED) != Z_OK) return {};
    if (HEADER + room >= block.size()) return {};
    out[0] = VERSION;
    for (size_t i{0}; i < 4; ++i) out[1 + i] = static_cast<unsigned char>(block.size() >> (8 * i));
    out.resize(HEADER + room);
    return out;
}

// Nothing unless the whole message is one stream that holds exactly the size it states, within the limit.
inline std::optional<std::vector<unsigned char>> Unpack(std::span<const unsigned char> wire, size_t limit)
{
    if (wire.size() <= HEADER || wire[0] != VERSION) return {};
    size_t size{0};
    for (size_t i{0}; i < 4; ++i) size |= size_t{wire[1 + i]} << (8 * i);
    if (size < SMALLEST || size > limit || wire.size() >= size) return {};
    std::vector<unsigned char> out(size);
    uLongf made = size;
    uLong read = wire.size() - HEADER;
    if (uncompress2(out.data(), &made, wire.data() + HEADER, &read) != Z_OK) return {};
    if (made != size || read != wire.size() - HEADER) return {};
    return out;
}

} // namespace pgn::packed
