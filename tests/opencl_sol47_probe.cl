static inline uint sol47_item(__local uint *tile, PgnNumber origin, uint span,
                             __global const uint *row, uint mark) {
    if (mark) {
        pgn_mark_local(tile, origin, span, row);
        return 0u;
    }
    uint phase;
    const uint first = pgn_first_mark(origin, row, &phase);
    return first ^ (phase << 20u);
}

__kernel void probe_sieve_band(__global uint *out, uint lo, uint mid, uint hi,
                              __global const uint *primes, __global const uint *patterns,
                              uint begin, uint end, uint mark, uint extra_barriers,
                              __global uint *roots, __local uint *tile) {
    const uint group = (uint)get_group_id(0), lane = (uint)get_local_id(0);
    const uint lanes = (uint)get_local_size(0);
    const PgnNumber origin = pgn_add(pgn_number(lo, mid, hi),
                                     pgn_number(group * PGN_TILE_SPAN, 0u, 0u));
    pgn_pattern_words(tile, lane, lanes, origin, PGN_TILE_WORDS, patterns);
    barrier(CLK_LOCAL_MEM_FENCE);

    const uint stripe_lanes = lanes / 4u;
    const uint stripe_span = 420u * ((PGN_TILE_SPAN / 420u + stripe_lanes - 1u) / stripe_lanes);
    const uint prime = lane / stripe_lanes, offset = lane % stripe_lanes * stripe_span;
    uint checksum = 0u;
    if (prime >= begin && prime < end && offset < PGN_TILE_SPAN) {
        const PgnNumber stripe = pgn_add(origin, pgn_number(offset, 0u, 0u));
        checksum = sol47_item(tile + offset / 420u * 3u, stripe,
                              min(stripe_span, PGN_TILE_SPAN - offset), primes + 3u * prime, mark);
    }
    // Keep each band's original production lane, including the first partial round.
    const uint first = 4u + lane;
    const uint start = first + (begin > first ? (begin - first + lanes - 1u) / lanes * lanes : 0u);
    for (uint i = start; i < end; i += lanes)
        checksum += sol47_item(tile, origin, PGN_TILE_SPAN, primes + 3u * i, mark);
    if (!mark && begin < end)
        roots[group * lanes + lane] = checksum;

    // The extra-barrier control retains the same pattern and output.
    for (uint i = 0u; i < extra_barriers; ++i)
        barrier(CLK_LOCAL_MEM_FENCE);
    barrier(CLK_LOCAL_MEM_FENCE);
    pgn_store(tile, lane, lanes, PGN_TILE_WORDS, out + group * PGN_TILE_WORDS);
}
