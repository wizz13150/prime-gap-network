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

static inline PgnNumber pgn_half(PgnNumber a) {
    return pgn_number((a.word[0] >> 1) | (a.word[1] << 31),
                      (a.word[1] >> 1) | (a.word[2] << 31), a.word[2] >> 1);
}

static inline PgnNumber pgn_mod_add(PgnNumber a, PgnNumber b, PgnNumber n) {
    // Both operands are below n, so their sum fits well inside 96 bits.
    const PgnNumber sum = pgn_add(a, b);
    return pgn_at_least(sum, n) ? pgn_sub(sum, n) : sum;
}

static inline void pgn_mul_add(uint *t, PgnNumber a, uint b) {
    uint carry = 0;
    for (uint j = 0; j < 3; ++j) {
        const uint lo = a.word[j] * b;
        const uint sum = lo + t[j];
        t[j] = sum + carry;
        carry = mul_hi(a.word[j], b) + (sum < lo) + (t[j] < sum);
    }
    const uint next = t[3] + carry;
    t[4] += next < carry;
    t[3] = next;
}

static inline PgnNumber pgn_mont_mul(PgnNumber a, PgnNumber b, PgnNumber n, uint inverse) {
    PGN_SQUARE_COUNT();
    uint t[5] = {0, 0, 0, 0, 0};
    for (uint i = 0; i < 3; ++i) {
        pgn_mul_add(t, a, b.word[i]);
        pgn_mul_add(t, n, t[0] * inverse);
        for (uint j = 0; j < 4; ++j)
            t[j] = t[j + 1];
        t[4] = 0;
    }
    // Montgomery reduction leaves a value below 2n.
    const PgnNumber result = pgn_number(t[0], t[1], t[2]);
    return pgn_at_least(result, n) ? pgn_sub(result, n) : result;
}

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

__constant uint pgn_period[] = {2431, 437, 899, 1517, 2021};
__constant uint pgn_period_inverse[] = {1557, 257, 259, 242, 1535};
__constant uint pgn_period_reciprocal[] = {1766749, 9828300, 4777494, 2831224, 2125169};
__constant uint pgn_pattern_offset[] = {0, 7293, 8604, 11301, 15852};

enum {
    PGN_TILE_WORDS = 4095, PGN_TILE_SPAN = 573300, PGN_SEGMENT_SPAN = 860160,
    PGN_SMALL_LIMIT = 47, PGN_MEDIUM_LIMIT = 8191, PGN_SIEVE_LIMIT = 65521,
    PGN_PATTERN_WORDS = 21915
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
    uint rem = 0u;
    for (int i = 2; i >= 0; --i) {
        rem = pgn_mod((rem << 16) | (origin.word[i] >> 16), p, reciprocal);
        rem = pgn_mod((rem << 16) | (origin.word[i] & 65535u), p, reciprocal);
    }
    return rem;
}

static inline uint pgn_first_mark(PgnNumber origin, __global const uint *row, uint *phase) {
    const uint p = row[0];
    const uint rem = pgn_root(origin, p, row[1]);
    const uint first = rem ? p - rem : 0u;
    const uint multiplier = ((first % 210u) * row[2]) % 210u;
    const uint adjust = pgn_adjust[multiplier];
    *phase = pgn_rank[(multiplier + adjust) % 210u];
    return first + adjust * p;
}

static inline void pgn_pattern_words(__local uint *tile, uint lane, uint lanes,
                                     PgnNumber origin, uint words, __global const uint *patterns) {
    uint phase[5];
    for (uint i = 0u; i < 5u; ++i) {
        const uint p = pgn_period[i];
        const uint r = pgn_root(origin, p, pgn_period_reciprocal[i]);
        phase[i] = pgn_mod(r * pgn_period_inverse[i], p, pgn_period_reciprocal[i]);
    }
    for (uint w = lane; w < words; w += lanes) {
        uint result = 0u;
        for (uint i = 0u; i < 5u; ++i) {
            const uint cycle = pgn_mod(phase[i] + w / 3u, pgn_period[i], pgn_period_reciprocal[i]);
            result |= patterns[pgn_pattern_offset[i] + cycle * 3u + w % 3u];
        }
        tile[w] = result;
    }
}

static inline void pgn_medium(__local uint *tile, uint lane, uint lanes, PgnNumber origin,
                              uint span, __global const uint *primes, uint medium_count) {
    for (uint i = lane; i < medium_count; i += lanes) {
        __global const uint *row = primes + 3u * i;
        const uint p = row[0];
        uint phase = 0u;
        uint value = pgn_first_mark(origin, row, &phase);
        while (value < span) {
            const uint slot = pgn_slot(value);
            atomic_or(tile + slot / 32u, 1u << (slot % 32u));
#ifdef PGN_OPENCL_CPU
            ++pgn_local_marks;
#endif
            value += p * pgn_step[phase];
            phase = phase == 47u ? 0u : phase + 1u;
        }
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

__kernel void pgn_sieve(uint lo, uint mid, uint hi, uint span,
                        __global const uint *primes, uint medium_count,
                        __global const uint *patterns, __global uint *bitmap, __local uint *tile) {
    const uint lanes = (uint)get_local_size(0);
    const uint group = (uint)get_group_id(0);
    const uint offset = group * PGN_TILE_SPAN;
    const uint left = span - offset;
    const uint length = left < PGN_TILE_SPAN ? left : PGN_TILE_SPAN;
    const uint words = length / 420u * 3u;
    const PgnNumber origin = pgn_add(pgn_number(lo, mid, hi), pgn_number(offset, 0u, 0u));
    PGN_PHASE(pgn_pattern_words(tile, lane, lanes, origin, words, patterns));
    PGN_BARRIER();
    PGN_PHASE(pgn_medium(tile, lane, lanes, origin, length, primes, medium_count));
    PGN_BARRIER();
    PGN_PHASE(pgn_store(tile, lane, lanes, words, bitmap + group * PGN_TILE_WORDS));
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
                        __global uint *bitmap) {
    const uint lanes = (uint)get_local_size(0);
    const uint offset = (uint)get_group_id(0) * PGN_SEGMENT_SPAN;
    const uint left = span - offset;
    const uint length = left < PGN_SEGMENT_SPAN ? left : PGN_SEGMENT_SPAN;
    const PgnNumber origin = pgn_add(pgn_number(lo, mid, hi), pgn_number(offset, 0u, 0u));
    PGN_PHASE(pgn_large_segment(lane, lanes, offset, length, origin, primes,
                                medium_count, prime_count, bitmap));
}

#undef PGN_PHASE
#undef PGN_BARRIER

__constant uint pgn_bases[] = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37};

typedef struct {
    uint first, last;
    uint tests, extra, jumps, rows;
} PgnSlice;

typedef struct {
    uint tests, extra, jumps;
} PgnWalkCounts;

typedef struct {
    uint tests, extra, jumps, rows, offset;
} PgnLink;

enum { PGN_SLICE_SPAN = 14700, PGN_LINK_WIDTH = 32 };
#define PGN_NO_POSITION 0xffffffffu
__constant ulong pgn_no_tail = (ulong)-1;

static inline uint pgn_bit_length(PgnNumber n) {
    for (int i = 2; i >= 0; --i) {
        if (n.word[i])
            return (uint)i * 32u + 32u - clz(n.word[i]);
    }
    return 0u;
}

static inline PgnNumber pgn_scale(uint base, PgnNumber value, PgnNumber n) {
    if (base == 2u)
        return pgn_mod_add(value, value, n);
    PgnNumber result = value;
    for (int bit = 30 - (int)clz(base); bit >= 0; --bit) {
        result = pgn_mod_add(result, result, n);
        if ((base >> bit) & 1u)
            result = pgn_mod_add(result, value, n);
    }
    return result;
}

static inline PgnNumber pgn_power(PgnNumber n, PgnNumber d, uint bits, uint inverse,
                             PgnNumber one, uint base) {
    PgnNumber value = pgn_scale(base, one, n);
    for (uint i = bits - 1u; i != 0u;) {
        --i;
        value = pgn_mont_mul(value, value, n, inverse);
        if ((d.word[i / 32u] >> (i % 32u)) & 1u)
            value = pgn_scale(base, value, n);
    }
    return value;
}

static inline uint pgn_base2(PgnNumber n, PgnNumber d, uint shifts, uint bits, uint inverse,
                             PgnNumber one, PgnNumber minus_one) {
    PgnNumber value = pgn_power(n, d, bits, inverse, one, 2u);
    uint strong = pgn_equal(value, one);
    for (uint i = 1u; i < shifts; ++i) {
        if (pgn_equal(value, one))
            break;
        if (pgn_equal(value, minus_one)) {
            strong = 1u;
            value = one;
            break;
        }
        value = pgn_mont_mul(value, value, n, inverse);
    }
    strong |= pgn_equal(value, minus_one);
    const uint negative = ((n.word[0] >> 1u) ^ (n.word[0] >> 2u)) & 1u;
    const uint euler = pgn_equal(value, negative ? minus_one : one);
    return euler | (strong << 1u);
}

static inline int pgn_strong(PgnNumber n, PgnNumber d, uint shifts, uint bits, uint inverse,
                             PgnNumber one, PgnNumber minus_one, uint base) {
    PgnNumber value = pgn_power(n, d, bits, inverse, one, base);
    if (pgn_equal(value, one) || pgn_equal(value, minus_one))
        return 1;
    for (uint i = 1u; i < shifts; ++i) {
        value = pgn_mont_mul(value, value, n, inverse);
        if (pgn_equal(value, minus_one))
            return 1;
        if (pgn_equal(value, one))
            break;
    }
    return 0;
}

static inline int pgn_prime(PgnNumber n, PgnWalkCounts *counts) {
    const PgnNumber one = pgn_number(1u, 0u, 0u);
    uint inverse = 1u;
    for (uint i = 0; i < 5u; ++i)
        inverse *= 2u - n.word[0] * inverse;
    inverse = 0u - inverse;
    PgnNumber d = pgn_sub(n, one);
    uint shifts = 0u;
    while ((d.word[0] & 1u) == 0u) {
        d = pgn_half(d);
        ++shifts;
    }
    const uint bits = pgn_bit_length(d);
    const uint top = bits + shifts - 1u;
    PgnNumber mont_one = pgn_number(0u, 0u, 0u);
    mont_one.word[top / 32u] = 1u << (top % 32u);
    for (uint i = top; i < 96u; ++i)
        mont_one = pgn_mod_add(mont_one, mont_one, n);
    const PgnNumber minus_one = pgn_sub(n, mont_one);
    ++counts->tests;
    if (pgn_base2(n, d, shifts, bits, inverse, mont_one, minus_one) != 3u)
        return 0;
    for (uint i = 1u; i < sizeof(pgn_bases) / sizeof(pgn_bases[0]); ++i) {
        ++counts->extra;
        if (!pgn_strong(n, d, shifts, bits, inverse, mont_one, minus_one, pgn_bases[i]))
            return 0;
    }
    return 1;
}

static inline uint pgn_lower_slot(uint value) {
    const uint first = value / 210u * 48u;
    uint lo = first, hi = first + 48u;
    while (lo < hi) {
        const uint mid = lo + (hi - lo) / 2u;
        if (pgn_value(mid) < value)
            lo = mid + 1u;
        else
            hi = mid;
    }
    return lo;
}

static inline uint pgn_low_bit(uint word) {
    return 31u - clz(word & (0u - word));
}

static inline uint pgn_next(__global const uint *bitmap, uint lo, uint hi) {
    if (lo >= hi)
        return PGN_NO_POSITION;
    uint index = lo / 32u;
    const uint last = (hi - 1u) / 32u;
    uint live = ~bitmap[index] & (0xffffffffu << (lo % 32u));
    while (!live && index < last)
        live = ~bitmap[++index];
    if (!live)
        return PGN_NO_POSITION;
    const uint slot = index * 32u + pgn_low_bit(live);
    return slot < hi ? slot : PGN_NO_POSITION;
}

static inline uint pgn_prev(__global const uint *bitmap, uint lo, uint hi) {
    if (lo >= hi)
        return PGN_NO_POSITION;
    uint index = (hi - 1u) / 32u;
    const uint first = lo / 32u;
    uint live = ~bitmap[index] & (0xffffffffu >> (31u - (hi - 1u) % 32u));
    while (!live && index > first)
        live = ~bitmap[--index];
    if (!live)
        return PGN_NO_POSITION;
    const uint slot = index * 32u + 31u - clz(live);
    return slot >= lo ? slot : PGN_NO_POSITION;
}

static inline uint pgn_find_prime(__global const uint *bitmap, PgnNumber origin,
                                  uint lo, uint hi, uint backward, PgnWalkCounts *counts) {
    uint slot = backward ? pgn_prev(bitmap, lo, hi) : pgn_next(bitmap, lo, hi);
    while (slot != PGN_NO_POSITION) {
        const uint number = pgn_value(slot);
        if (pgn_prime(pgn_add(origin, pgn_number(number, 0u, 0u)), counts))
            return slot;
        slot = backward ? pgn_prev(bitmap, lo, slot) : pgn_next(bitmap, slot + 1u, hi);
    }
    return PGN_NO_POSITION;
}

static inline void pgn_record(__global ulong *rows, uint row, ulong lower, ulong upper) {
    rows[2u * row] = lower;
    rows[2u * row + 1u] = upper;
}

__kernel void pgn_walk(uint lo, uint mid, uint hi, uint begin, uint end, uint slice_span,
                       uint threshold, ulong offset, uint first_slice, uint end_slice,
                       __global const uint *bitmap, __global PgnSlice *slices,
                       uint stride, __global ulong *scratch) {
    const uint id = first_slice + (uint)get_global_id(0);
    if (id >= end_slice)
        return;
    __global ulong *rows = scratch + 2u * id * stride;
    rows[0] = pgn_no_tail;
    uint row_count = 0u;
    const uint lower = begin + id * slice_span;
    const uint remaining = end - lower;
    const uint upper = lower + (remaining < slice_span ? remaining : slice_span);
    const uint stop = pgn_lower_slot(upper);
    const PgnNumber origin = pgn_number(lo, mid, hi);
    PgnWalkCounts work = {0u, 0u, 0u};
    uint p = pgn_find_prime(bitmap, origin, pgn_lower_slot(lower), stop, 0u, &work);
    const uint first = p == PGN_NO_POSITION ? PGN_NO_POSITION : pgn_value(p);
    uint last = first;
    while (p != PGN_NO_POSITION) {
        const uint available = upper - last;
        const uint limit = available > threshold ? pgn_lower_slot(last + threshold) : stop;
        uint q = pgn_find_prime(bitmap, origin, p + 1u, limit, 1u, &work);
        if (q != PGN_NO_POSITION) {
            ++work.jumps;
        } else {
            q = pgn_find_prime(bitmap, origin, limit, stop, 0u, &work);
            if (q != PGN_NO_POSITION)
                pgn_record(rows, ++row_count, offset + last, offset + pgn_value(q));
        }
        p = q;
        if (p != PGN_NO_POSITION)
            last = pgn_value(p);
    }
    const PgnSlice summary = {first, last, work.tests, work.extra, work.jumps, row_count};
    slices[id] = summary;
}

__kernel void pgn_links(uint size, uint threshold, ulong offset, __global const PgnSlice *slices,
                        __global const ulong *tail, uint stride, __global ulong *scratch,
                        __global PgnLink *partials) {
    const uint id = (uint)get_global_id(0);
    const uint begin = id * PGN_LINK_WIDTH;
    if (begin >= size)
        return;
    uint previous = begin;
    while (previous && slices[previous - 1u].last == PGN_NO_POSITION)
        --previous;
    ulong last = previous ? offset + slices[previous - 1u].last : *tail;
    PgnLink sum = {0u, 0u, 0u, 0u, 0u};
    for (uint i = begin; i < size && i - begin < PGN_LINK_WIDTH; ++i) {
        const PgnSlice part = slices[i];
        sum.tests += part.tests;
        sum.extra += part.extra;
        sum.jumps += part.jumps;
        sum.rows += part.rows;
        if (part.first == PGN_NO_POSITION)
            continue;
        const ulong first = offset + part.first;
        if (last != pgn_no_tail && first - last >= threshold) {
            pgn_record(scratch, i * stride, last, first);
            ++sum.rows;
        }
        last = offset + part.last;
    }
    partials[id] = sum;
}

__kernel void pgn_commit(uint size, uint links, ulong offset, __global const PgnSlice *slices,
                         __global PgnLink *partials, __global ulong *tail, __global ulong *stats) {
    uint end = size;
    while (end && slices[end - 1u].last == PGN_NO_POSITION)
        --end;
    if (end)
        *tail = offset + slices[end - 1u].last;
    ulong tests = 0u, extra = 0u, jumps = 0u;
    uint rows = 0u;
    for (uint i = 0u; i < links; ++i) {
        const PgnLink part = partials[i];
        tests += part.tests;
        extra += part.extra;
        jumps += part.jumps;
        partials[i].offset = rows;
        rows += part.rows;
    }
    stats[0] = tests;
    stats[1] = extra;
    stats[2] = jumps;
    stats[3] = rows;
}

__kernel void pgn_pack(uint size, uint stride, __global const PgnSlice *slices,
                       __global const PgnLink *partials, __global const ulong *scratch,
                       uint capacity, __global const ulong *stats, __global ulong *gaps) {
    const uint id = (uint)get_global_id(0);
    const uint begin = id * PGN_LINK_WIDTH;
    if (begin >= size || stats[3] > capacity)
        return;
    uint output = partials[id].offset;
    for (uint i = begin; i < size && i - begin < PGN_LINK_WIDTH; ++i) {
        __global const ulong *rows = scratch + 2u * i * stride;
        const uint first = rows[0] == pgn_no_tail ? 1u : 0u;
        for (uint row = first; row <= slices[i].rows; ++row)
            pgn_record(gaps, output++, rows[2u * row], rows[2u * row + 1u]);
    }
}
