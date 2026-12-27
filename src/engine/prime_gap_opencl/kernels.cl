// OpenCL C 1.2. The CPU fixture schedules the same group phases in series.
typedef struct {
    uint word[3];
} PgnNumber;

enum { PGN_TILE_WORDS = 64 };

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

__constant uint pgn_bases[] = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41};

static inline int pgn_prime(PgnNumber n) {
    // Callers supply odd integers in the supported 68-bit range.
    const PgnNumber one = pgn_number(1, 0, 0);
    const PgnNumber zero = pgn_number(0, 0, 0);
    uint inverse = 1;
    for (uint i = 0; i < 5; ++i)
        inverse *= 2u - n.word[0] * inverse;
    inverse = 0u - inverse;

    PgnNumber d = pgn_sub(n, one);
    uint shifts = 0;
    while ((d.word[0] & 1u) == 0) {
        d = pgn_half(d);
        ++shifts;
    }

    PgnNumber mont_one = one;
    for (uint i = 0; i < 96; ++i)
        mont_one = pgn_mod_add(mont_one, mont_one, n);
    const PgnNumber mont_minus_one = pgn_sub(n, mont_one);

    PgnNumber base = zero;
    uint previous_base = 0;
    for (uint i = 0; i < sizeof(pgn_bases) / sizeof(pgn_bases[0]); ++i) {
        for (uint j = previous_base; j < pgn_bases[i]; ++j)
            base = pgn_mod_add(base, mont_one, n);
        previous_base = pgn_bases[i];

        PgnNumber exponent = d;
        PgnNumber power = base;
        PgnNumber value = mont_one;
        do {
            if (exponent.word[0] & 1u)
                value = pgn_mont_mul(value, power, n, inverse);
            exponent = pgn_half(exponent);
            if (pgn_equal(exponent, zero))
                break;
            power = pgn_mont_mul(power, power, n, inverse);
        } while (1);

        if (pgn_equal(value, mont_one) || pgn_equal(value, mont_minus_one))
            continue;
        uint j = 1;
        for (; j < shifts; ++j) {
            value = pgn_mont_mul(value, value, n, inverse);
            if (pgn_equal(value, mont_minus_one))
                break;
        }
        if (j == shifts)
            return 0;
    }
    return 1;
}

static inline uint pgn_small_mod(PgnNumber n, uint p) {
    uint rem = 0;
    for (int j = 2; j >= 0; --j) {
        rem = ((rem << 16) | (n.word[j] >> 16)) % p;
        rem = ((rem << 16) | (n.word[j] & 65535u)) % p;
    }
    return rem;
}

static inline void pgn_tile_clear(__local uint *tile, uint lane, uint lanes) {
    for (uint word = lane; word < PGN_TILE_WORDS; word += lanes)
        tile[word] = 0;
}

static inline void pgn_tile_mark(__local uint *tile, uint lane, uint lanes, PgnNumber start,
                                 uint count, __global const uint *primes, uint prime_count) {
    for (uint i = lane; i < prime_count; i += lanes) {
        const uint p = primes[i];
        const uint rem = pgn_small_mod(start, p);
        for (uint index = rem ? p - rem : 0; index < count; index += p)
            atomic_or(tile + index / 32u, 1u << (index % 32u));
    }
}

static inline void pgn_tile_store(__local const uint *tile, __global uint *sieve,
                                  uint lane, uint lanes, uint count) {
    for (uint word = lane; word < (count + 31u) / 32u; word += lanes)
        sieve[word] = tile[word];
}

#ifdef PGN_OPENCL_CPU
#define PGN_PHASE(call) for (uint lane = 0; lane < lanes; ++lane) { call; }
#define PGN_BARRIER() ((void)0)
#else
#define PGN_PHASE(call) { const uint lane = (uint)get_local_id(0); call; }
#define PGN_BARRIER() barrier(CLK_LOCAL_MEM_FENCE)
#endif

__kernel void pgn_sieve(uint lo, uint mid, uint hi, uint count, __global const uint *primes,
                        uint prime_count, __global uint *sieve, __local uint *tile) {
    const uint lanes = (uint)get_local_size(0);
    const uint word = (uint)get_group_id(0) * PGN_TILE_WORDS;
    const uint offset = word * 32u;
    const uint left = count - offset;
    const uint span = left < PGN_TILE_WORDS * 32u ? left : PGN_TILE_WORDS * 32u;
    const PgnNumber start = pgn_add(pgn_number(lo, mid, hi), pgn_number(offset, 0, 0));
    PGN_PHASE(pgn_tile_clear(tile, lane, lanes));
    PGN_BARRIER();
    PGN_PHASE(pgn_tile_mark(tile, lane, lanes, start, span, primes, prime_count));
    PGN_BARRIER();
    PGN_PHASE(pgn_tile_store(tile, sieve + word, lane, lanes, span));
}

#undef PGN_PHASE
#undef PGN_BARRIER

__kernel void pgn_walk(uint lo, uint mid, uint hi, uint count, uint first_word,
                       __global const uint *sieve, __global uint *bitmap) {
    const uint word = first_word + (uint)get_global_id(0);
    const uint offset = 32u * word;
    if (offset >= count)
        return;
    const uint marks = sieve[word];
    uint active = count - offset;
    if (active > 32u)
        active = 32u;
    uint result = 0;
    for (uint bit = 0; bit < active; ++bit) {
        if ((marks >> bit) & 1u)
            continue;
        const PgnNumber n = pgn_add(pgn_number(lo, mid, hi), pgn_number(offset + bit, 0, 0));
        if (pgn_prime(n))
            result |= 1u << bit;
    }
    bitmap[word] = result;
}
