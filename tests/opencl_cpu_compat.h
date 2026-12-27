#pragma once

#include <cstddef>
#include <cstdint>

namespace pgn_cpu {
using uint = std::uint32_t;
using ulong = std::uint64_t;
using uchar = std::uint8_t;
inline thread_local ulong pgn_local_marks = 0;
inline thread_local ulong pgn_global_marks = 0;
inline thread_local ulong pgn_squares = 0;
inline thread_local std::size_t group_id = 0;
inline thread_local std::size_t global_id = 0;
inline thread_local std::size_t local_size = 1;

inline std::size_t get_group_id(unsigned) { return group_id; }
inline std::size_t get_global_id(unsigned) { return global_id; }
inline std::size_t get_local_size(unsigned) { return local_size; }

inline uint mul_hi(uint a, uint b) {
    return uint((std::uint64_t(a) * b) >> 32);
}

inline void atomic_or(uint *word, uint value) {
    *word |= value;
}

inline uint clz(uint value) {
    uint count = 0;
    for (uint mask = 1u << 31u; mask && !(value & mask); mask >>= 1u)
        ++count;
    return count;
}

#define PGN_SQUARE_COUNT() ((void)++pgn_squares)
#define PGN_OPENCL_CPU
#define __kernel inline
#define __constant constexpr
#define __global
#define __local
#include "../src/engine/prime_gap_opencl/kernels.cl"
#undef __local
#undef __global
#undef __constant
#undef __kernel
#undef PGN_OPENCL_CPU
#undef PGN_SQUARE_COUNT
} // namespace pgn_cpu
