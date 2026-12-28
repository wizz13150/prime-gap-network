#include "../src/engine/prime_gap_opencl/kernels.cl"

#ifdef PGN_PIECES
#define PGN_PROBE_SIMD __attribute__((intel_reqd_sub_group_size(8)))
#else
#define PGN_PROBE_SIMD
#endif

static inline uint probe_mix(uint value) {
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    return value;
}

PGN_PROBE_SIMD __kernel void probe_square(__global uint *out, uint rounds) {
    const uint id = (uint)get_global_id(0);
    const uint lo = probe_mix(id) | 1u;
    const PgnNumber n = pgn_radix_number(pgn_number(lo, 0x22222222u, 8u));
    PgnNumber a = pgn_radix_number(pgn_number(id + 1u, probe_mix(id + 1u), 4u));
    uint inverse = 1u;
    for (uint i = 0; i < 5; ++i)
        inverse *= 2u - lo * inverse;
    for (uint i = 0; i < rounds; ++i)
        a = pgn_square(a, n, 0u - inverse);
    out[id] = a.word[0] ^ a.word[1] ^ a.word[2];
}

PGN_PROBE_SIMD __kernel void probe_euler(__global uint *out, uint rounds) {
    const uint id = (uint)get_global_id(0);
    uint hits = 0u;
    for (uint i = 0; i < rounds; ++i) {
        const uint lo = probe_mix(id * rounds + i) | 1u;
        hits += (uint)pgn_euler(pgn_number(lo, probe_mix(lo), 8u));
    }
    out[id] = hits;
}

PGN_PROBE_SIMD __kernel void probe_seed(__global uint *out, uint rounds) {
    const uint id = (uint)get_global_id(0);
    uint state = probe_mix(id);
    for (uint i = 0u; i < rounds; ++i) {
        const PgnNumber raw = pgn_number(state | 1u, probe_mix(state), 8u);
        const PgnNumber n = pgn_radix_number(raw);
        uint next;
        PgnNumber one;
        const PgnNumber value = pgn_euler_seed(raw, n, &one, &next);
        state = value.word[0] ^ value.word[1] ^ value.word[2] ^ one.word[0] ^ next ^ pgn_inverse(n.word[0]);
    }
    out[id] = state;
}

PGN_PROBE_SIMD __kernel void probe_shift(__global uint *out, uint rounds) {
    const uint id = (uint)get_global_id(0);
    const PgnNumber n = pgn_radix_number(pgn_number(probe_mix(id) | 1u, 0x22222222u, 8u));
    PgnNumber a = pgn_radix_number(pgn_number(id + 1u, probe_mix(id + 1u), 4u));
    for (uint i = 0; i < rounds; ++i)
        a = pgn_reduce(pgn_shift_small(a, 1u), n);
    out[id] = a.word[0] ^ a.word[1] ^ a.word[2];
}

PGN_PROBE_SIMD __kernel void probe_finish(__global uint *out, uint rounds, uint normalize) {
    const uint id = (uint)get_global_id(0);
    const PgnNumber raw = pgn_number(probe_mix(id) | 1u, 0x22222222u, 8u);
    const PgnNumber n = pgn_radix_number(raw);
    const PgnNumber one = pgn_radix_number(pgn_number(probe_mix(id + 1u), id, 2u));
    uint state = probe_mix(id + 2u);
    for (uint i = 0u; i < rounds; ++i) {
        const uint high = normalize ? state >> 25u : state >> 30u;
        PgnNumber value = pgn_radix_number(pgn_number(probe_mix(state), probe_mix(state + 1u), high));
        if (normalize) {
            value = pgn_reduce(value, pgn_shift_small(n, 3u));
            value = pgn_reduce(value, pgn_shift_small(n, 2u));
            value = pgn_reduce(pgn_reduce(value, pgn_shift_small(n, 1u)), n);
        }
        state = value.word[0] ^ (value.word[1] + i + (uint)pgn_euler_matches(raw, n, value, one));
    }
    out[id] = state;
}

__kernel void probe_first_mark(__global uint *out, uint rounds, __global const uint *primes) {
    const uint id = (uint)get_global_id(0);
    PgnNumber origin = pgn_number(probe_mix(id), probe_mix(id + 1u), 8u);
    for (uint i = 0; i < rounds; ++i) {
        uint phase;
        origin.word[0] = pgn_first_mark(origin, primes + 3u * ((id + i) % 256u), &phase) ^ (phase << 20u);
    }
    out[id] = origin.word[0];
}

__kernel void probe_sieve_io(__global uint *out, uint rounds, uint patterned,
                            __global const uint *patterns, __local uint *tile) {
    const uint group = (uint)get_group_id(0), lane = (uint)get_local_id(0);
    const uint lanes = (uint)get_local_size(0);
    if (patterned) {
        const PgnNumber origin = pgn_number(group * PGN_TILE_SPAN, 0x22222222u, 8u);
        pgn_pattern_words(tile, lane, lanes, origin, PGN_TILE_WORDS, patterns, PGN_PATTERN_COUNT);
    } else {
        for (uint w = lane; w < PGN_TILE_WORDS; w += lanes)
            tile[w] = group + w + rounds;
    }
    barrier(CLK_LOCAL_MEM_FENCE);
    pgn_store(tile, lane, lanes, PGN_TILE_WORDS, out + group * PGN_TILE_WORDS);
}

__kernel void probe_roots(__global uint *out, uint rounds, __global const uint2 *primes) {
    const uint id = (uint)get_global_id(0);
    PgnNumber origin = pgn_number(probe_mix(id), probe_mix(id + 1u), 8u);
    for (uint i = 0; i < rounds; ++i) {
        const uint2 row = primes[(id + i) % 256u];
        origin.word[0] = pgn_root(origin, row.x, row.y) + (i << 20u);
    }
    out[id] = origin.word[0];
}

__kernel void probe_atomics(__global uint *out, uint rounds, uint layout,
                            __local uint *tile) {
    const uint lane = (uint)get_local_id(0);
    const uint stride = layout == 0u ? 1u : 16u;
    const uint word = layout == 2u ? 0u : lane * stride;
    for (uint index = lane; index < 512u; index += (uint)get_local_size(0))
        tile[index] = 0u;
    barrier(CLK_LOCAL_MEM_FENCE);
    for (uint i = 0; i < rounds; ++i)
        atomic_or(tile + word, 1u << ((i + lane) % 32u));
    barrier(CLK_LOCAL_MEM_FENCE);
    out[get_global_id(0)] = tile[word];
}

__kernel void probe_bitmap(__global uint *out, uint rounds, __global const uint *bitmap) {
    const uint id = (uint)get_global_id(0);
    ulong slot = (ulong)(probe_mix(id) % 2097152u);
    uint reads = 0u;
    for (uint i = 0; i < rounds; ++i)
        slot = pgn_next(bitmap, (slot + 1u) % 2097152u, 2097152u, &reads) % 2097152u;
    out[id] = (uint)slot;
}

__kernel void probe_residency(__global uint *out, uint rounds, __global uint *groups,
                              __local uint *tile) {
    const uint lane = (uint)get_local_id(0);
    if (lane == 0u)
        atomic_max(groups + 1, atomic_inc(groups) + 1u);
    tile[lane] = 0u;
    barrier(CLK_LOCAL_MEM_FENCE);
    for (uint i = 0; i < rounds; ++i)
        atomic_or(tile + lane, 1u << (i % 32u));
    barrier(CLK_LOCAL_MEM_FENCE);
    if (lane == 0u)
        atomic_dec(groups);
    out[get_global_id(0)] = tile[lane];
}
