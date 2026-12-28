"""Replay SOL-46's Iris Xe sieve loops with exact integer wheel counts.

Sampled tiles retain their real starts and lengths. Mark slots count the largest
trip count per SIMD16 instruction stream, times 16. Useful slots stay in their
own band. Masked slots are attributed to the longest-running lane's band, with
ties going to the earliest lane. The replay has no timing model for roots, LDS
atomics, memory banks or barriers.
"""

import argparse
from bisect import bisect_left, bisect_right
from dataclasses import dataclass
from math import gcd, isqrt


TILE_SPAN = 114_660
ORIGIN = 150_034_613_206_400_186_460
PHYSICAL_SPAN = 8_053_064_040
ALIGNMENT = 420
LANES = 32
SIMD = 16
STRIPED_PRIMES = 4
STRIPES = LANES // STRIPED_PRIMES
BANDS = (53, 256, 4096, 20_000, 80_001)
WHEEL = [value for value in range(210) if gcd(value, 210) == 1]
RANK = [bisect_left(WHEEL, value) for value in range(210)]


@dataclass
class Band:
    primes: int = 0
    roots: int = 0
    hits: int = 0
    empty_tiles: int = 0
    masked_slots: int = 0
    full_roots: int = 0
    full_hits: int = 0


def primes_below(stop):
    composite = bytearray(stop)
    for prime in range(2, isqrt(stop - 1) + 1):
        if not composite[prime]:
            start = prime * prime
            composite[start:stop:prime] = b'\x01' * ((stop - 1 - start) // prime + 1)
    return [prime for prime in range(BANDS[0], stop) if not composite[prime]]


def wheel_count(stop):
    cycles, residue = divmod(stop, 210)
    return cycles * len(WHEEL) + RANK[residue]


def mark_count(start, stop, prime):
    # Multiples p*k are candidates exactly when k is coprime to 210.
    return wheel_count((stop + prime - 1) // prime) - wheel_count((start + prime - 1) // prime)


def account_waves(counts, bands):
    steps = []
    for first in range(0, len(counts), SIMD):
        wave = counts[first:first + SIMD]
        marks, band = max(wave, key=lambda lane: lane[0])
        bands[band].masked_slots += marks * SIMD - sum(count for count, _ in wave)
        steps.append(marks)
    return steps + [0] * (LANES // SIMD - len(steps))


def replay(origin, physical_span, tile_span, samples, sieve_limit):
    stripe_span = ALIGNMENT * ((tile_span // ALIGNMENT + STRIPES - 1) // STRIPES)
    tile_count = (physical_span + tile_span - 1) // tile_span
    tail_span = physical_span - (tile_count - 1) * tile_span
    roots_per_striped_prime = (
        (tile_count - 1) * ((tile_span + stripe_span - 1) // stripe_span)
        + (tail_span + stripe_span - 1) // stripe_span)
    bands = [Band() for _ in BANDS[:-1]]
    primes = []
    for index, prime in enumerate(primes_below(sieve_limit + 1)):
        band = bisect_right(BANDS, prime) - 1
        primes.append((prime, band))
        bands[band].primes += 1
        bands[band].full_roots += roots_per_striped_prime if index < STRIPED_PRIMES else tile_count
        bands[band].full_hits += mark_count(origin, origin + physical_span, prime)

    sample_count = min(samples or tile_count, tile_count)
    barrier_slots = 0
    for sample in range(sample_count):
        tile = (2 * sample + 1) * tile_count // (2 * sample_count)
        tile_start = origin + tile * tile_span
        tile_end = min(tile_start + tile_span, origin + physical_span)
        counts = []
        for prime, band in primes[:STRIPED_PRIMES]:
            stats = bands[band]
            hits = 0
            for stripe in range(STRIPES):
                start = tile_start + stripe * stripe_span
                marks = 0
                if start < tile_end:
                    marks = mark_count(start, min(tile_end, start + stripe_span), prime)
                    stats.roots += 1
                counts.append((marks, band))
                hits += marks
            stats.hits += hits
            stats.empty_tiles += hits == 0
        wave_steps = account_waves(counts, bands)

        for first in range(STRIPED_PRIMES, len(primes), LANES):
            counts = []
            for prime, band in primes[first:first + LANES]:
                marks = mark_count(tile_start, tile_end, prime)
                stats = bands[band]
                stats.roots += 1
                stats.hits += marks
                stats.empty_tiles += marks == 0
                counts.append((marks, band))
            for wave, steps in enumerate(account_waves(counts, bands)):
                wave_steps[wave] += steps

        # Mark iterations only, with every iteration assumed to cost the same.
        barrier_slots += LANES * max(wave_steps) - SIMD * sum(wave_steps)
    return bands, sample_count, tile_count, barrier_slots


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--origin', type=int, default=ORIGIN)
    parser.add_argument('--span', type=int, default=PHYSICAL_SPAN, help='physical sieve span')
    parser.add_argument('--tile-span', type=int, default=TILE_SPAN)
    parser.add_argument('--samples', type=int, default=257, help='evenly spaced tiles; 0 replays all')
    parser.add_argument('--sieve-limit', type=int, default=80_000)
    args = parser.parse_args()
    if args.origin < 0 or args.origin % ALIGNMENT:
        parser.error('origin must be a nonnegative multiple of 420')
    if any(size < ALIGNMENT or size % ALIGNMENT for size in (args.span, args.tile_span)):
        parser.error('span and tile span must be positive multiples of 420')
    if args.samples < 0 or not BANDS[0] <= args.sieve_limit < BANDS[-1]:
        parser.error('samples must be nonnegative and sieve limit must be in [53, 80000]')
    bands, sample_count, tile_count, barrier_slots = replay(
        args.origin, args.span, args.tile_span, args.samples, args.sieve_limit)
    print(f'# origin={args.origin} span={args.span} tile_span={args.tile_span} '
          f'tiles={sample_count}/{tile_count} lanes={LANES} simd={SIMD} cutoff={args.sieve_limit}')
    print('primes_from,primes_to_exclusive,prime_count,sample_root_calls,sample_marks,'
          'sample_empty_pairs,sample_mark_slots,full_root_calls,full_marks')
    for lower, upper, band in zip(BANDS, BANDS[1:], bands):
        print(lower, upper, band.primes, band.roots, band.hits,
              band.empty_tiles, band.hits + band.masked_slots, band.full_roots, band.full_hits, sep=',')
    print(f'# barrier_skew_slots_mark_model={barrier_slots}')


if __name__ == '__main__':
    main()
