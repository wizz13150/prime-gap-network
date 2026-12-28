// OpenCL C 1.2. The CPU fixture schedules the same group phases in series.
#ifndef PGN_OPENCL_CPU
#define PGN_SQUARE_COUNT() ((void)0)
#endif
typedef struct {
    uint word[3];
} PgnNumber;

static inline PgnNumber pgn_number(uint lo, uint mid, uint hi) {
    PgnNumber result = {{lo, mid, hi}};
    return result;
}

static inline int pgn_equal(PgnNumber a, PgnNumber b) {
    return a.word[0] == b.word[0] && a.word[1] == b.word[1] && a.word[2] == b.word[2];
}

static inline int pgn_at_least(PgnNumber a, PgnNumber b) {
    for (int i = 2; i >= 0; --i) {
        if (a.word[i] != b.word[i])
            return a.word[i] > b.word[i];
    }
    return 1;
}

static inline PgnNumber pgn_add(PgnNumber a, PgnNumber b) {
    uint carry = 0;
    for (uint i = 0; i < 3; ++i) {
        const uint sum = a.word[i] + b.word[i];
        a.word[i] = sum + carry;
        carry = (sum < b.word[i]) | (a.word[i] < sum);
    }
    return a;
}

static inline PgnNumber pgn_sub(PgnNumber a, PgnNumber b) {
    uint borrow = 0;
    for (uint i = 0; i < 3; ++i) {
        const uint diff = a.word[i] - b.word[i];
        const uint next = (a.word[i] < b.word[i]) | (diff < borrow);
        a.word[i] = diff - borrow;
        borrow = next;
    }
    return a;
}

#ifndef PGN_RADIX
#define PGN_RADIX 32
#endif
#if PGN_RADIX == 24
#define PGN_MASK 0x00ffffffu
#elif PGN_RADIX == 32
#define PGN_MASK 0xffffffffu
#else
#error Unsupported Montgomery radix
#endif

static inline PgnNumber pgn_reduce(PgnNumber a, PgnNumber n) {
    PgnNumber difference;
    uint borrow = 0u;
    for (uint i = 0; i < 3; ++i) {
        const uint word = a.word[i] - n.word[i];
        difference.word[i] = (word - borrow) & PGN_MASK;
        borrow = (a.word[i] < n.word[i]) | (word < borrow);
    }
    return borrow ? a : difference;
}

static inline PgnNumber pgn_shift_small(PgnNumber a, uint bits) {
    const uint shift = PGN_RADIX - 1u - bits;
    return pgn_number((a.word[0] << bits) & PGN_MASK,
                      ((a.word[1] << bits) | ((a.word[0] >> shift) >> 1u)) & PGN_MASK,
                      (a.word[2] << bits) | ((a.word[1] >> shift) >> 1u));
}

#if PGN_RADIX == 24
static inline ulong pgn_mul24(uint a, uint b) {
    return (ulong)(a & PGN_MASK) * (ulong)(b & PGN_MASK);
}

static inline uint pgn_inverse_product(uint a, uint b) {
    return (a * b) & PGN_MASK;
}

static inline PgnNumber pgn_square_raw(PgnNumber a, PgnNumber n, uint inverse) {
    PGN_SQUARE_COUNT();
    const uint x = a.word[0], y = a.word[1], z = a.word[2];
    const uint l = n.word[0], m = n.word[1], h = n.word[2];
    // Each column fits in 51 bits. Carry only when cancelling or storing a limb.
    ulong col = pgn_mul24(x, x);
    const uint q0 = pgn_inverse_product((uint)col, inverse);
    col = ((col + pgn_mul24(q0, l)) >> 24) + (pgn_mul24(x, y) << 1) + pgn_mul24(q0, m);
    const uint q1 = pgn_inverse_product((uint)col, inverse);
    col = ((col + pgn_mul24(q1, l)) >> 24) + (pgn_mul24(x, z) << 1) + pgn_mul24(y, y) +
          pgn_mul24(q0, h) + pgn_mul24(q1, m);
    const uint q2 = pgn_inverse_product((uint)col, inverse);
    col = ((col + pgn_mul24(q2, l)) >> 24) + (pgn_mul24(y, z) << 1) +
          pgn_mul24(q1, h) + pgn_mul24(q2, m);
    const uint lo = (uint)col & PGN_MASK;
    col = (col >> 24) + pgn_mul24(z, z) + pgn_mul24(q2, h);
    return pgn_number(lo, (uint)col & PGN_MASK, (uint)(col >> 24));
}
#else
static inline void pgn_mul_add(uint *t, PgnNumber a, uint b) {
    uint carry = 0u;
    for (uint j = 0; j < 3; ++j) {
        const ulong sum = (ulong)a.word[j] * b + t[j] + carry;
        t[j] = (uint)sum;
        carry = (uint)(sum >> 32);
    }
    t[3] += carry;
}

static inline PgnNumber pgn_square_raw(PgnNumber a, PgnNumber n, uint inverse) {
    PGN_SQUARE_COUNT();
    uint t[4] = {0, 0, 0, 0};
    for (uint i = 0; i < 3; ++i) {
        pgn_mul_add(t, a, a.word[i]);
        pgn_mul_add(t, n, t[0] * inverse);
        for (uint j = 0; j < 3; ++j)
            t[j] = t[j + 1];
        t[3] = 0;
    }
    return pgn_number(t[0], t[1], t[2]);
}
#endif

static inline PgnNumber pgn_square(PgnNumber a, PgnNumber n, uint inverse) {
    return pgn_reduce(pgn_square_raw(a, n, inverse), n);
}

static inline PgnNumber pgn_radix_number(PgnNumber n) {
#if PGN_RADIX == 24
    return pgn_number(n.word[0] & PGN_MASK, ((n.word[0] >> 24) | (n.word[1] << 8)) & PGN_MASK,
                      (n.word[1] >> 16) | (n.word[2] << 16));
#else
    return n;
#endif
}

static inline PgnNumber pgn_radix_bit(uint bit) {
    PgnNumber result = {{0u, 0u, 0u}};
    result.word[bit / PGN_RADIX] = 1u << (bit % PGN_RADIX);
    return result;
}

static inline float pgn_upper(PgnNumber a) {
#if PGN_RADIX == 24
    const float scale = 0x1p-24f;
#else
    const float scale = 0x1p-32f;
#endif
    return (float)a.word[2] + (float)a.word[1] * scale;
}

static inline PgnNumber pgn_power_shift(PgnNumber a, PgnNumber n, uint bits, float reciprocal) {
#ifdef PGN_OPENCL_CPU
    typedef std::int64_t SignedLimb;
#else
    typedef long SignedLimb;
#endif
    // At most 14 bits per step. The estimate is within one quotient unit.
    // Integer carries and correction determine the exact residue.
    while (bits) {
        const uint shift = bits < 14u ? bits : 14u;
        const uint scale = 1u << shift;
        const uint q = (uint)((pgn_upper(a) * (float)scale) * reciprocal);
        SignedLimb carry = 0;
        for (uint i = 0; i < 3; ++i) {
            const SignedLimb word = (SignedLimb)a.word[i] * scale - (SignedLimb)n.word[i] * q + carry;
            a.word[i] = (uint)word & PGN_MASK;
            carry = word >> PGN_RADIX;
        }
        if (carry < 0) {
            ulong sum = 0;
            for (uint i = 0; i < 3; ++i) {
                sum = (ulong)a.word[i] + n.word[i] + (sum >> PGN_RADIX);
                a.word[i] = (uint)sum & PGN_MASK;
            }
        } else {
            a = pgn_reduce(a, n);
        }
        bits -= shift;
    }
    return a;
}

static inline uint pgn_bit_length(PgnNumber n) {
    for (int i = 2; i >= 0; --i) {
        if (n.word[i])
            return (uint)i * 32u + 32u - clz(n.word[i]);
    }
    return 0u;
}

static inline uint pgn_bit(PgnNumber n, uint bit) {
    return (n.word[bit / 32u] >> (bit % 32u)) & 1u;
}

static inline uint pgn_inverse(uint low) {
    uint inverse = 1u;
    for (uint i = 0; i < 5; ++i)
        inverse *= 2u - low * inverse;
    return 0u - inverse;
}

static inline PgnNumber pgn_euler_seed(PgnNumber raw, PgnNumber n, PgnNumber *one, uint *next) {
    const uint top = pgn_bit_length(raw) - 1u;
    // For odd n, the exponent is n >> 1. Its leading window denotes a power
    // of two below n. Encoding it costs shifts but no Montgomery squares.
    uint bit = top;
    uint prefix = 0u;
    while (bit && 2u * prefix + pgn_bit(raw, bit) <= top) {
        prefix = 2u * prefix + pgn_bit(raw, bit);
        --bit;
    }
    const float reciprocal = 1.0f / pgn_upper(n);
    *one = pgn_power_shift(pgn_radix_bit(top), n, 3u * PGN_RADIX - top, reciprocal);
    *next = bit;
    return pgn_power_shift(*one, n, prefix, reciprocal);
}

static inline int pgn_euler_matches(PgnNumber raw, PgnNumber n, PgnNumber value, PgnNumber one) {
    if (((raw.word[0] >> 1u) ^ (raw.word[0] >> 2u)) & 1u) {
        for (uint i = 0, borrow = 0; i < 3; ++i) {
            const uint sum = n.word[i] - one.word[i];
            const uint next_borrow = (n.word[i] < one.word[i]) | (sum < borrow);
            if (value.word[i] != ((sum - borrow) & PGN_MASK))
                return 0;
            borrow = next_borrow;
        }
        return 1;
    }
    return pgn_equal(value, one);
}

static inline int pgn_euler(PgnNumber raw) {
    const PgnNumber n = pgn_radix_number(raw);
    const uint inverse = pgn_inverse(n.word[0]);
    PgnNumber one;
    uint next;
    PgnNumber value = pgn_euler_seed(raw, n, &one, &next);
#if PGN_RADIX == 32
    // Two exponent bits use two squares and a shift of at most three.
    // With n < 2^71 and R = 2^96, REDC(a^2) < 2n for a < 16n.
    while (next >= 2u) {
        value = pgn_square_raw(value, n, inverse);
        value = pgn_square_raw(value, n, inverse);
        value = pgn_shift_small(value, 2u * pgn_bit(raw, next) + pgn_bit(raw, next - 1u));
        next -= 2u;
    }
    if (next)
        value = pgn_shift_small(pgn_square_raw(value, n, inverse), pgn_bit(raw, next));
    value = pgn_reduce(value, pgn_shift_small(n, 3u));
    value = pgn_reduce(value, pgn_shift_small(n, 2u));
    value = pgn_reduce(pgn_reduce(value, pgn_shift_small(n, 1u)), n);
#else
    while (next) {
        value = pgn_square(value, n, inverse);
        if (pgn_bit(raw, next--))
            value = pgn_reduce(pgn_shift_small(value, 1u), n);
    }
#endif
    return pgn_euler_matches(raw, n, value, one);
}

#undef PGN_MASK

__constant uchar pgn_wheel[] = {
    1, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 53, 59, 61, 67, 71, 73, 79, 83, 89, 97, 101, 103,
    107, 109, 113, 121, 127, 131, 137, 139, 143, 149, 151, 157, 163, 167, 169, 173, 179, 181, 187, 191, 193, 197, 199, 209,
};
__constant uchar pgn_rank[] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 2, 0, 0, 0, 3, 0, 4, 0, 0, 0, 5,
    0, 0, 0, 0, 0, 6, 0, 7, 0, 0, 0, 0, 0, 8, 0, 0, 0, 9, 0, 10, 0, 0, 0, 11,
    0, 0, 0, 0, 0, 12, 0, 0, 0, 0, 0, 13, 0, 14, 0, 0, 0, 0, 0, 15, 0, 0, 0, 16,
    0, 17, 0, 0, 0, 0, 0, 18, 0, 0, 0, 19, 0, 0, 0, 0, 0, 20, 0, 0, 0, 0, 0, 0,
    0, 21, 0, 0, 0, 22, 0, 23, 0, 0, 0, 24, 0, 25, 0, 0, 0, 26, 0, 0, 0, 0, 0, 0,
    0, 27, 0, 0, 0, 0, 0, 28, 0, 0, 0, 29, 0, 0, 0, 0, 0, 30, 0, 31, 0, 0, 0, 32,
    0, 0, 0, 0, 0, 33, 0, 34, 0, 0, 0, 0, 0, 35, 0, 0, 0, 0, 0, 36, 0, 0, 0, 37,
    0, 38, 0, 0, 0, 39, 0, 0, 0, 0, 0, 40, 0, 41, 0, 0, 0, 0, 0, 42, 0, 0, 0, 43,
    0, 44, 0, 0, 0, 45, 0, 46, 0, 0, 0, 0, 0, 0, 0, 0, 0, 47,
};
__constant uchar pgn_adjust[] = {
    1, 0, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 1, 0, 3, 2, 1, 0, 1, 0, 3, 2, 1, 0,
    5, 4, 3, 2, 1, 0, 1, 0, 5, 4, 3, 2, 1, 0, 3, 2, 1, 0, 1, 0, 3, 2, 1, 0,
    5, 4, 3, 2, 1, 0, 5, 4, 3, 2, 1, 0, 1, 0, 5, 4, 3, 2, 1, 0, 3, 2, 1, 0,
    1, 0, 5, 4, 3, 2, 1, 0, 3, 2, 1, 0, 5, 4, 3, 2, 1, 0, 7, 6, 5, 4, 3, 2,
    1, 0, 3, 2, 1, 0, 1, 0, 3, 2, 1, 0, 1, 0, 3, 2, 1, 0, 7, 6, 5, 4, 3, 2,
    1, 0, 5, 4, 3, 2, 1, 0, 3, 2, 1, 0, 5, 4, 3, 2, 1, 0, 1, 0, 3, 2, 1, 0,
    5, 4, 3, 2, 1, 0, 1, 0, 5, 4, 3, 2, 1, 0, 5, 4, 3, 2, 1, 0, 3, 2, 1, 0,
    1, 0, 3, 2, 1, 0, 5, 4, 3, 2, 1, 0, 1, 0, 5, 4, 3, 2, 1, 0, 3, 2, 1, 0,
    1, 0, 3, 2, 1, 0, 1, 0, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0,
};
__constant uchar pgn_step[] = {
    10, 2, 4, 2, 4, 6, 2, 6, 4, 2, 4, 6, 6, 2, 6, 4, 2, 6, 4, 6, 8, 4, 2, 4,
    2, 4, 8, 6, 4, 6, 2, 4, 6, 2, 6, 6, 4, 2, 4, 6, 2, 6, 4, 2, 4, 2, 10, 2,
};

__constant uint pgn_period[] = {
    2431, 437, 899, 1517, 2021,
#if defined(PGN_EXPANDED_SIEVE) || defined(PGN_OPENCL_CPU)
    3127, 4087, 5183, 6557, 8633, 10403, 11663, 14351, 17947, 20711,
    23707, 27221, 30967, 34571, 38021, 41989, 50621, 53357, 57599, 64507,
#endif
};
__constant uint pgn_period_inverse[] = {
    1557, 257, 259, 242, 1535,
#if defined(PGN_EXPANDED_SIEVE) || defined(PGN_OPENCL_CPU)
    1020, 1917, 4603, 1046, 5817, 322, 361, 11925, 8418, 5375,
    7733, 20675, 14525, 8972, 1720, 19095, 2290, 31379, 16594, 2611,
#endif
};
__constant uint pgn_period_reciprocal[] = {
    1766749, 9828300, 4777494, 2831224, 2125169,
#if defined(PGN_EXPANDED_SIEVE) || defined(PGN_OPENCL_CPU)
    1373510, 1050885, 828664, 655020, 497505, 412858, 368255, 299280, 239313, 207376,
    181168, 157781, 138694, 124236, 112963, 102287, 84845, 80494, 74566, 66581,
#endif
};
__constant uint pgn_pattern_offset[] = {
    0, 7293, 8604, 11301, 15852,
#if defined(PGN_EXPANDED_SIEVE) || defined(PGN_OPENCL_CPU)
    24219, 33600, 45861, 61410, 81081, 106980, 138189, 173178, 216231, 270072,
    332205, 403326, 484989, 577890, 681603, 795666, 921633, 1073496, 1233567, 1406364,
#endif
};

#ifndef PGN_TILE_DIVISOR
#define PGN_TILE_DIVISOR 1
#endif
enum {
    PGN_TILE_WORDS = 4095 / PGN_TILE_DIVISOR, PGN_TILE_SPAN = 573300 / PGN_TILE_DIVISOR,
    PGN_SEGMENT_SPAN = 860160,
    PGN_SMALL_LIMIT = 47, PGN_SIEVE_LIMIT = 80000, PGN_EXPANDED_SMALL_LIMIT = 257,
    PGN_PATTERN_COUNT = 5, PGN_EXPANDED_PATTERN_COUNT = 25,
    PGN_PATTERN_WORDS = 21915, PGN_EXPANDED_PRIMES = 40,
    PGN_WHEEL_SIZE = 48
};

static inline uint pgn_slot(uint value) {
    return value / 210u * 48u + pgn_rank[value % 210u];
}

static inline uint pgn_value(uint slot) {
    return slot / 48u * 210u + pgn_wheel[slot % 48u];
}

static inline uint pgn_mod(uint value, uint p, uint reciprocal) {
    const uint r = value - mul_hi(value, reciprocal) * p;
    return r >= p ? r - p : r;
}

static inline uint pgn_root(PgnNumber origin, uint p, uint reciprocal) {
    // The upper origin word is at most 128, including alignment. For p <= 80000,
    // the final two-limb dividend has at most one carry past bit 31.
    const uint radix = 0u - p * reciprocal;
    const uint high = pgn_mod(origin.word[2] * radix + pgn_mod(origin.word[1], p, reciprocal),
                              p, reciprocal);
    const ulong combined = (ulong)high * radix + pgn_mod(origin.word[0], p, reciprocal);
    const uint rem = pgn_mod((uint)combined, p, reciprocal) + (uint)(combined >> 32) * radix;
    return rem >= p ? rem - p : rem;
}

static inline uint pgn_first_from_residue(uint rem, __global const uint *row, uint *phase) {
    const uint p = row[0];
    const uint first = rem ? p - rem : 0u;
    const uint multiplier = (first * row[2]) % 210u;
    const uint adjust = pgn_adjust[multiplier];
    *phase = pgn_rank[(multiplier + adjust) % 210u];
    return first + adjust * p;
}

static inline uint pgn_first_mark(PgnNumber origin, __global const uint *row, uint *phase) {
    return pgn_first_from_residue(pgn_root(origin, row[0], row[1]), row, phase);
}

static inline uint pgn_seeded_root(uint seed, uint delta, uint p, uint reciprocal) {
    const uint rem = seed + pgn_mod(delta, p, reciprocal);
    return rem >= p ? rem - p : rem;
}

static inline void pgn_pattern_words(__local uint *tile, uint lane, uint lanes,
                                     PgnNumber origin, uint words, __global const uint *patterns,
                                     uint count) {
    uint phase[sizeof(pgn_period) / sizeof(pgn_period[0])];
    for (uint i = 0u; i < count; ++i) {
        const uint p = pgn_period[i];
        const uint r = pgn_root(origin, p, pgn_period_reciprocal[i]);
        phase[i] = pgn_mod(r * pgn_period_inverse[i] + lane, p, pgn_period_reciprocal[i]);
    }
    // Each pattern phase covers three words. Every period exceeds the group size.
    for (uint c = lane; c < words / 3u; c += lanes) {
        uint a = 0u, b = 0u, d = 0u;
        for (uint i = 0u; i < count; ++i) {
            const uint index = pgn_pattern_offset[i] + phase[i] * 3u;
            a |= patterns[index];
            b |= patterns[index + 1u];
            d |= patterns[index + 2u];
            const uint next = phase[i] + lanes;
            phase[i] = next >= pgn_period[i] ? next - pgn_period[i] : next;
        }
        tile[c * 3u] = a;
        tile[c * 3u + 1u] = b;
        tile[c * 3u + 2u] = d;
    }
}

static inline void pgn_local_bit(__local uint *tile, uint slot) {
    atomic_or(tile + slot / 32u, 1u << (slot % 32u));
#ifdef PGN_OPENCL_CPU
    ++pgn_local_marks;
#endif
}

static inline void pgn_mark_local(__local uint *tile, uint span, __global const uint *row,
                                  uint rem, uint expanded, __global const uint *steps) {
    const uint p = row[0];
    uint phase = 0u;
    uint value = pgn_first_from_residue(rem, row, &phase);
    if (expanded && p < 4096u) {
        // A wheel step is affine in the quotient of p by 210.
        const uint whole = (p / 210u) * PGN_WHEEL_SIZE;
        const uint limit = span / 210u * PGN_WHEEL_SIZE;
        steps += PGN_WHEEL_SIZE * pgn_rank[p % 210u];
        for (uint slot = pgn_slot(value); slot < limit;) {
            pgn_local_bit(tile, slot);
            const uint step = steps[phase];
            slot += whole * (step & 15u) + (step >> 4);
            phase = phase == 47u ? 0u : phase + 1u;
        }
        return;
    }
    while (value < span) {
        pgn_local_bit(tile, pgn_slot(value));
        value += p * pgn_step[phase];
        phase = phase == 47u ? 0u : phase + 1u;
    }
}

static inline void pgn_medium(__local uint *tile, uint lane, uint lanes, PgnNumber origin,
                              uint span, __global const uint *primes, uint medium_count,
                              uint expanded, __global const uint *steps,
                              __global const uint *seeds, uint delta) {
    uint first = expanded ? PGN_EXPANDED_PRIMES : 0u;
#ifdef PGN_IRIS_XE
    if (!expanded) {
        // Share the four densest marking loops over 420-aligned slices.
        first = min(medium_count, 4u);
        const uint stripe_lanes = lanes / 4u;
        const uint stripe_span = 420u * ((PGN_TILE_SPAN / 420u + stripe_lanes - 1u) / stripe_lanes);
        const uint prime = lane / stripe_lanes;
        const uint offset = (lane % stripe_lanes) * stripe_span;
        if (prime < first && offset < span) {
            const PgnNumber stripe = pgn_add(origin, pgn_number(offset, 0u, 0u));
            const __global uint *row = primes + 3u * prime;
            pgn_mark_local(tile + offset / 420u * 3u, min(stripe_span, span - offset), row,
                           pgn_root(stripe, row[0], row[1]), expanded, steps);
        }
    }
#endif
    for (uint i = first + lane; i < medium_count; i += lanes) {
        const __global uint *row = primes + 3u * i;
        const uint rem = expanded ? pgn_seeded_root(seeds[i], delta, row[0], row[1])
                                  : pgn_root(origin, row[0], row[1]);
        pgn_mark_local(tile, span, row, rem, expanded, steps);
    }
}

static inline void pgn_store(__local const uint *tile, uint lane, uint lanes,
                             uint words, __global uint *bitmap) {
    for (uint w = lane; w < words; w += lanes)
        bitmap[w] = tile[w];
}

#ifdef PGN_OPENCL_CPU
#define PGN_PHASE(call) for (uint lane = 0u; lane < lanes; ++lane) { call; }
#define PGN_BARRIER() ((void)0)
#else
#define PGN_PHASE(call) { const uint lane = (uint)get_local_id(0); call; }
#define PGN_BARRIER() barrier(CLK_LOCAL_MEM_FENCE)
#endif

#if defined(PGN_EXPANDED_SIEVE) && defined(PGN_IRIS_XE)
__attribute__((intel_reqd_sub_group_size(8)))
#endif
__kernel void pgn_sieve(uint lo, uint mid, uint hi, uint span,
                        __global const uint *primes, uint medium_count,
                        __global const uint *patterns, __global uint *bitmap, ulong word_offset,
                        __local uint *tile
#if defined(PGN_EXPANDED_SIEVE) || defined(PGN_OPENCL_CPU)
                        , __global const uint *roots, uint prime_count
#endif
#ifdef PGN_OPENCL_CPU
                        , uint expanded
#endif
                        ) {
#ifndef PGN_OPENCL_CPU
#ifdef PGN_EXPANDED_SIEVE
    const uint expanded = 1u;
#else
    const uint expanded = 0u, prime_count = 0u;
    const __global uint *roots = 0;
#endif
#endif
    const uint lanes = (uint)get_local_size(0);
    const uint group = (uint)get_group_id(0);
    const uint offset = group * PGN_TILE_SPAN;
    const uint left = span - offset;
    const uint length = left < PGN_TILE_SPAN ? left : PGN_TILE_SPAN;
    const uint words = length / 420u * 3u;
    const PgnNumber origin = pgn_add(pgn_number(lo, mid, hi), pgn_number(offset, 0u, 0u));
    const uint count = expanded ? PGN_EXPANDED_PATTERN_COUNT : PGN_PATTERN_COUNT;
    PGN_PHASE(pgn_pattern_words(tile, lane, lanes, origin, words, patterns, count));
    PGN_BARRIER();
    const ulong delta = word_offset / 3u * 420u + offset;
    const __global uint *seeds = expanded ? roots + (delta >> 32) * prime_count : roots;
    PGN_PHASE(pgn_medium(tile, lane, lanes, origin, length, primes, medium_count,
                         expanded, patterns + PGN_PATTERN_WORDS, seeds, (uint)delta));
    PGN_BARRIER();
    PGN_PHASE(pgn_store(tile, lane, lanes, words, bitmap + word_offset + group * PGN_TILE_WORDS));
}

static inline void pgn_large_segment(uint lane, uint lanes, uint offset, uint length,
                                     PgnNumber origin, __global const uint *primes,
                                     uint medium_count, uint prime_count, __global uint *bitmap) {
    for (uint i = medium_count + lane; i < prime_count; i += lanes) {
        __global const uint *row = primes + 3u * i;
        const uint p = row[0];
        uint phase = 0u;
        uint value = pgn_first_mark(origin, row, &phase);
        while (value < length) {
            const uint slot = pgn_slot(offset + value);
            atomic_or(bitmap + slot / 32u, 1u << (slot % 32u));
#ifdef PGN_OPENCL_CPU
            ++pgn_global_marks;
#endif
            value += p * pgn_step[phase];
            phase = phase == 47u ? 0u : phase + 1u;
        }
    }
}

__kernel void pgn_large(uint lo, uint mid, uint hi, uint span,
                        __global const uint *primes, uint medium_count, uint prime_count,
                        __global uint *bitmap, ulong word_offset) {
    const uint lanes = (uint)get_local_size(0);
    const uint offset = (uint)get_group_id(0) * PGN_SEGMENT_SPAN;
    const uint left = span - offset;
    const uint length = left < PGN_SEGMENT_SPAN ? left : PGN_SEGMENT_SPAN;
    const PgnNumber origin = pgn_add(pgn_number(lo, mid, hi), pgn_number(offset, 0u, 0u));
    PGN_PHASE(pgn_large_segment(lane, lanes, offset, length, origin, primes,
                                medium_count, prime_count, bitmap + word_offset));
}

#undef PGN_PHASE
#undef PGN_BARRIER

__constant uchar pgn_class30[] = {1, 7, 11, 13, 17, 19, 23, 29};
__constant ulong pgn_no_position = (ulong)-1;
enum { PGN_INIT, PGN_BACK, PGN_FORWARD, PGN_DONE, PGN_JOBS_PER_LANE = 4 };

static inline ulong pgn_class_count(ulong stop) {
    ulong count = stop / 30u * 8u;
    const uint rest = (uint)(stop % 30u);
    for (uint i = 0; i < 8; ++i)
        count += pgn_class30[i] < rest;
    return count;
}

static inline ulong pgn_class_value(ulong slot) {
    return slot / 8u * 30u + pgn_class30[slot % 8u];
}

static inline ulong pgn_walk_value(ulong slot) {
    return slot / 48u * 210u + pgn_wheel[slot % 48u];
}

static inline ulong pgn_lower_slot_adjusted(ulong value, uint *adjust) {
    const ulong first = value / 210u * 48u;
    const uint rest = (uint)(value % 210u);
    *adjust = pgn_adjust[rest];
    return first + pgn_rank[rest + *adjust];
}

static inline ulong pgn_lower_slot(ulong value) {
    uint adjust;
    return pgn_lower_slot_adjusted(value, &adjust);
}

static inline uint pgn_live_word(__global const uint *bitmap, ulong index, uint *reads) {
#ifdef PGN_COUNT_BITMAP
    ++*reads;
#else
    (void)reads;
#endif
    return ~bitmap[index];
}

static inline ulong pgn_next(__global const uint *bitmap, ulong lo, ulong hi, uint *reads) {
    if (lo >= hi)
        return pgn_no_position;
    ulong index = lo / 32u;
    const ulong last = (hi - 1u) / 32u;
    uint live = pgn_live_word(bitmap, index, reads) & (0xffffffffu << (lo % 32u));
    while (!live && index < last)
        live = pgn_live_word(bitmap, ++index, reads);
    if (!live)
        return pgn_no_position;
    const ulong slot = index * 32u + 31u - clz(live & (0u - live));
    return slot < hi ? slot : pgn_no_position;
}

static inline ulong pgn_prev(__global const uint *bitmap, ulong lo, ulong hi, uint *reads) {
    if (lo >= hi)
        return pgn_no_position;
    ulong index = (hi - 1u) / 32u;
    const ulong first = lo / 32u;
    uint live = pgn_live_word(bitmap, index, reads) & (0xffffffffu >> (31u - (hi - 1u) % 32u));
    while (!live && index > first)
        live = pgn_live_word(bitmap, --index, reads);
    if (!live)
        return pgn_no_position;
    const ulong slot = index * 32u + 31u - clz(live);
    return slot >= lo ? slot : pgn_no_position;
}

typedef struct {
    ulong class_origin, slots, search_end;
    uint threshold, jobs;
} PgnWalk;

typedef struct {
    ulong owner_end, anchor, cursor, forward;
    uint phase, tests, jumps, bitmap_reads;
} PgnJob;

static inline PgnJob pgn_job(PgnWalk walk, uint id) {
    const ulong per_job = walk.slots / walk.jobs;
    const ulong lo = pgn_class_value(per_job * id) + walk.class_origin;
    const ulong hi = pgn_class_value(id + 1u == walk.jobs ? walk.slots : per_job * (id + 1u)) +
                     walk.class_origin;
    const PgnJob job = {hi, 0u, pgn_lower_slot(lo), 0u, PGN_INIT, 0u, 0u, 0u};
    return job;
}

static inline ulong pgn_request(__global const uint *bitmap, PgnWalk walk, PgnJob *job) {
    if (job->phase == PGN_BACK) {
        const ulong slot = pgn_prev(bitmap, job->anchor + 1u, job->cursor, &job->bitmap_reads);
        if (slot != pgn_no_position) {
            job->cursor = slot;
            return slot;
        }
        job->phase = PGN_FORWARD;
        job->cursor = job->forward;
    }
    if (job->phase != PGN_DONE) {
        const ulong slot = pgn_next(bitmap, job->cursor, walk.search_end, &job->bitmap_reads);
        if (slot != pgn_no_position) {
            job->cursor = slot + 1u;
            return slot;
        }
        job->phase = PGN_DONE;
    }
    return pgn_no_position;
}

static inline ulong pgn_accept(PgnWalk walk, PgnJob *job, ulong candidate) {
    const ulong value = pgn_walk_value(candidate);
    const ulong gap_start = job->phase == PGN_FORWARD ? pgn_walk_value(job->anchor) : pgn_no_position;
    job->jumps += job->phase != PGN_INIT;
    job->anchor = candidate;
    const ulong target = pgn_class_count(value - walk.class_origin + walk.threshold) - 1u;
    if (value >= job->owner_end || target >= walk.slots) {
        job->phase = PGN_DONE;
    } else {
        const ulong last = pgn_class_value(target) + walk.class_origin;
        uint adjust;
        job->forward = pgn_lower_slot_adjusted(last, &adjust);
        job->cursor = job->forward + (adjust == 0u);
        job->phase = PGN_BACK;
    }
    if (gap_start != pgn_no_position && (uint)(value - gap_start) >= walk.threshold)
        return gap_start;
    return pgn_no_position;
}

static inline ulong pgn_test_candidate(PgnNumber origin, PgnWalk walk, PgnJob *job, ulong slot) {
    const ulong value = pgn_walk_value(slot);
    ++job->tests;
    if (pgn_euler(pgn_add(origin, pgn_number((uint)value, (uint)(value >> 32), 0u))))
        return pgn_accept(walk, job, slot);
    return pgn_no_position;
}

#ifndef PGN_OPENCL_CPU
static inline void pgn_emit_gap(__global ulong *rows, __global uint *stats, uint capacity,
                                ulong lower, ulong slot) {
    if (lower == pgn_no_position)
        return;
    const uint index = atomic_inc(stats + 2);
    if (index < capacity) {
        rows[2u * index] = lower;
        rows[2u * index + 1u] = lower + (uint)(pgn_walk_value(slot) - lower);
    }
}

static inline void pgn_test_part(PgnNumber origin, PgnWalk walk, PgnJob *job, uint budget,
                                 __global const uint *bitmap, __global ulong *rows,
                                 __global uint *stats, uint capacity) {
    for (uint i = 0u; i < budget && job->phase != PGN_DONE; ++i) {
        const ulong slot = pgn_request(bitmap, walk, job);
        if (slot == pgn_no_position)
            break;
        const ulong lower = pgn_test_candidate(origin, walk, job, slot);
        pgn_emit_gap(rows, stats, capacity, lower, slot);
    }
}

#ifdef PGN_IRIS_XE
__attribute__((intel_reqd_sub_group_size(8)))
#endif
__kernel void pgn_walk(uint lo, uint mid, uint hi, ulong class_origin, ulong slots,
                       ulong search_end, uint threshold, uint jobs, uint first_group,
                       uint capacity, __global const uint *bitmap, __global ulong *rows,
                       __global uint *stats, __local uint *next, uint jobs_per_lane,
                       uint active_jobs, uint counts) {
    const PgnNumber origin = pgn_number(lo, mid, hi);
    const PgnWalk walk = {class_origin, slots, search_end, threshold, jobs};
    const uint lanes = (uint)get_local_size(0), lane = (uint)get_local_id(0);
    const uint group_jobs = lanes * jobs_per_lane;
    const uint begin = (first_group + (uint)get_group_id(0)) * group_jobs;
    const uint end = min(active_jobs, begin + group_jobs);
    if (!lane)
        *next = begin + lanes;
    barrier(CLK_LOCAL_MEM_FENCE);
    uint id = begin + lane;
    PgnJob job;
    if (id < end)
        job = pgn_job(walk, id);
    while (id < end) {
        ulong slot = pgn_request(bitmap, walk, &job);
        while (slot == pgn_no_position) {
            atomic_add(stats + counts, job.tests);
            atomic_add(stats + counts + 1, job.jumps);
#ifdef PGN_COUNT_BITMAP
            atomic_add(stats + counts + 2, job.bitmap_reads);
#endif
            id = atomic_inc(next);
            if (id >= end)
                break;
            job = pgn_job(walk, id);
            slot = pgn_request(bitmap, walk, &job);
        }
        if (id < end) {
            const ulong lower = pgn_test_candidate(origin, walk, &job, slot);
            pgn_emit_gap(rows, stats, capacity, lower, slot);
        }
    }
}

__kernel void pgn_walk_tail(uint lo, uint mid, uint hi, ulong class_origin, ulong slots,
                            ulong search_end, uint threshold, uint jobs, uint resume,
                            uint capacity, __global const uint *bitmap, __global ulong *rows,
                            __global uint *stats, __global PgnJob *state) {
    const PgnNumber origin = pgn_number(lo, mid, hi);
    const PgnWalk walk = {class_origin, slots, search_end, threshold, jobs};
    PgnJob job = resume ? *state : pgn_job(walk, jobs - 1u);
    const uint prior_tests = job.tests, prior_jumps = job.jumps;
#ifdef PGN_COUNT_BITMAP
    const uint prior_reads = job.bitmap_reads;
#endif
    pgn_test_part(origin, walk, &job, 64u, bitmap, rows, stats, capacity);
    stats[3] = job.phase != PGN_DONE;
    stats[0] += job.tests - prior_tests;
    stats[1] += job.jumps - prior_jumps;
#ifdef PGN_COUNT_BITMAP
    stats[4] += job.bitmap_reads - prior_reads;
#endif
    if (job.phase != PGN_DONE)
        *state = job;
}

#ifdef PGN_PART_WALK
#ifdef PGN_TRACE_LANES
#pragma OPENCL EXTENSION cl_intel_subgroups : enable
#endif
#ifdef PGN_IRIS_XE
__attribute__((intel_reqd_sub_group_size(8)))
#endif
__kernel void pgn_walk_part(uint lo, uint mid, uint hi, ulong class_origin, ulong slots,
                            ulong search_end, uint threshold, uint jobs, uint first_group,
                            uint capacity, __global const uint *bitmap, __global ulong *rows,
                            __global uint *stats, __global PgnJob *states, uint active_jobs,
                            uint resume, uint budget, __global uint *progress) {
    const uint lanes = (uint)get_local_size(0), lane = (uint)get_local_id(0);
    const uint id = (first_group + (uint)get_group_id(0)) * lanes + lane;
    uint4 counts = (uint4)(0u);
    if (id < active_jobs) {
        const PgnNumber origin = pgn_number(lo, mid, hi);
        const PgnWalk walk = {class_origin, slots, search_end, threshold, jobs};
        PgnJob job = resume ? states[id] : pgn_job(walk, id);
        const uint prior_tests = job.tests, prior_jumps = job.jumps;
#ifdef PGN_COUNT_BITMAP
        const uint prior_reads = job.bitmap_reads;
#endif
        pgn_test_part(origin, walk, &job, budget, bitmap, rows, stats, capacity);
        states[id] = job;
        counts = (uint4)(job.tests - prior_tests, job.jumps - prior_jumps, 0u, job.phase != PGN_DONE);
#ifdef PGN_COUNT_BITMAP
        counts.z = job.bitmap_reads - prior_reads;
#endif
    }

    __local uint4 totals[64];
    totals[lane] = counts;
#ifdef PGN_TRACE_LANES
    __local uint wave_slots[8];
    const uint peak = sub_group_reduce_max(counts.x);
    if (get_sub_group_local_id() == 0u)
        wave_slots[get_sub_group_id()] = get_sub_group_size() * peak;
#endif
    for (uint stride = lanes / 2u; stride; stride /= 2u) {
        barrier(CLK_LOCAL_MEM_FENCE);
        if (lane < stride)
            totals[lane] += totals[lane + stride];
    }
    if (!lane) {
        atomic_add(progress, totals[0].x);
        atomic_add(progress + 1, totals[0].y);
#ifdef PGN_COUNT_BITMAP
        atomic_add(progress + 2, totals[0].z);
#endif
        atomic_or(progress + 3, totals[0].w != 0u);
#ifdef PGN_TRACE_LANES
        uint slots = 0u;
        for (uint i = 0u; i < get_num_sub_groups(); ++i)
            slots += wave_slots[i];
        atomic_add(progress + 4, slots);
#endif
    }
}
#endif
#endif
