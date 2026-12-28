#include "../src/engine/prime_gap_opencl/kernels.cl"

static inline uint probe_mix(uint value) {
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    return value;
}

__kernel void probe_square(__global uint *out, uint rounds) {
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

__kernel void probe_euler(__global uint *out, uint rounds) {
    const uint id = (uint)get_global_id(0);
    uint hits = 0u;
    for (uint i = 0; i < rounds; ++i) {
        const uint lo = probe_mix(id * rounds + i) | 1u;
        hits += (uint)pgn_euler(pgn_number(lo, probe_mix(lo), 8u));
    }
    out[id] = hits;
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
