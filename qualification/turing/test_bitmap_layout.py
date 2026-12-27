"""CPU equivalence of the published and Turing class-30 tile layouts."""

from bisect import bisect_left
from functools import lru_cache
from math import gcd
from pathlib import Path
import re
import runpy
import shutil
from tempfile import TemporaryDirectory
import unittest


CUDA = Path(__file__).resolve().parents[2] / "src/engine/prime_gap_native"
WORD_SIZE = 64
WORD_MODULUS = 1 << WORD_SIZE
CLASSES = (1, 7, 11, 13, 17, 19, 23, 29)
CLASS_INDEX = tuple(CLASSES.index(r) if r in CLASSES else -1 for r in range(30))
EVENT_CLASSES = tuple(r for r in range(210) if gcd(r, 210) == 1)
WORD_PRIMES = (29, 31, 37, 41, 43, 47, 53)
PUBLISHED_SLOTS = 1 << 19
TURING_SLOTS = 1 << 18
CACHED_PRIMES = 7834 - 512


def primes_below(limit):
    flags = bytearray(b"\x01") * limit
    for p in range(2, 1 + int(limit ** 0.5)):
        if flags[p]:
            flags[p * p::p] = b"\x00" * ((limit - 1 - p * p) // p + 1)
    return tuple(p for p in range(7, limit) if flags[p])


PRIMES = primes_below(80000)


def slot(value):
    group, position = divmod(value, 30)
    index = CLASS_INDEX[position]
    if index < 0:
        raise ValueError(f"Not a class-30 value: {value}")
    return 8 * group + index


def offset(slot_index):
    return 30 * (slot_index // 8) + CLASSES[slot_index % 8]


def limb_mod(value, modulus):
    high, low = divmod(value, WORD_MODULUS)
    return (low % modulus + (high % modulus) * (WORD_MODULUS % modulus)) % modulus


def fastmod(value, p, reciprocal):
    quotient = value * reciprocal >> WORD_SIZE
    residue = value - quotient * p
    while residue >= p:
        residue -= p
    return residue


def origin_residue(origin, p):
    high, low = divmod(origin + 1, WORD_MODULUS)
    reciprocal = (WORD_MODULUS - 1) // p
    return fastmod(fastmod(high, p, reciprocal) * (WORD_MODULUS % p)
                   + fastmod(low, p, reciprocal), p, reciprocal)


@lru_cache(maxsize=None)
def wheel_steps(p, wheel):
    period = 210 if wheel == EVENT_CLASSES else 30
    positions = tuple(slot(p * r) for r in (*wheel, wheel[0] + period))
    return period, tuple(end - start for start, end in zip(positions, positions[1:]))


def first_event(origin, p, wheel, period):
    # Snap the first divisible number to the multiplier's wheel class.
    residue = origin_residue(origin, p)
    multiple = (origin + 1 + (-residue % p)) // p
    cycle, remainder = divmod(multiple, period)
    phase = bisect_left(wheel, remainder)
    if phase == len(wheel):
        cycle, phase = cycle + 1, 0
    return slot(p * (cycle * period + wheel[phase]) - origin), phase


def masks(name, count):
    text = (CUDA / name).read_text(encoding="utf-8")
    values = tuple(int(value, 16) for value in re.findall(r"(0x[0-9a-f]+)ULL", text))
    if len(values) != count:
        raise ValueError(f"Unexpected mask count in {name}: {len(values)}")
    return b"".join(value.to_bytes(8, "little") for value in values)


@lru_cache(maxsize=1)
def small_patterns():
    tiny = masks("pgn_tinywheel.cuh", 127)[:1001]
    low = masks("pgn_smallword.cuh", sum(WORD_PRIMES))
    periodic = bytes(sum(1 << i for i, n in enumerate(CLASSES)
                         if any((30 * block + n) % p == 0 for p in (17, 19, 23)))
                     for block in range(7429))
    low_patterns = []
    start = 0
    for p in WORD_PRIMES:
        stop = start + 8 * p
        low_patterns.append(low[start:stop])
        start = stop
    return tiny, periodic, low_patterns


def periodic_bits(pattern, start, length):
    start %= len(pattern)
    segment = (pattern * ((start + length + len(pattern) - 1) // len(pattern)))
    return int.from_bytes(segment[start:start + length], "little")


def bitmap_by_tiles(origin, slots, tile_slots, cached_count):
    output = bytearray()
    states = {}
    tiny, periodic, low_patterns = small_patterns()
    tiny_phase = limb_mod(origin, 30 * 1001) // 30
    low_phases = [limb_mod(origin, p) * pow(240, -1, p) % p for p in WORD_PRIMES]
    tile_bytes = tile_slots // 8
    for tile in range(slots // tile_slots):
        tile_origin = origin + tile * tile_bytes * 30
        bits = periodic_bits(tiny, tiny_phase, tile_bytes)
        bits |= periodic_bits(periodic, limb_mod(tile_origin, 30 * 7429) // 30, tile_bytes)
        for pattern, phase in zip(low_patterns, low_phases):
            bits |= periodic_bits(pattern, 8 * phase, tile_bytes)
        bitmap = bytearray(bits.to_bytes(tile_bytes, "little"))

        for index in range(13, len(PRIMES)):
            p = PRIMES[index]
            dense = index < 561
            wheel = EVENT_CLASSES if dense else CLASSES
            period, steps = wheel_steps(p, wheel)
            cached = index < cached_count
            phase_bits = 6 if dense else 3
            if tile and cached:
                packed = states[index]
                position, phase = divmod(packed, 1 << phase_bits)
            else:
                position, phase = first_event(tile_origin, p, wheel, period)
            while position < tile_slots:
                bitmap[position >> 3] |= 1 << (position & 7)
                position += steps[phase]
                phase += 1
                if phase == len(steps):
                    phase = 0
            if cached:
                states[index] = ((position - tile_slots) << phase_bits) | phase
                if states[index] > 0xFFFFFFFF:
                    raise ValueError("Packed carry overflows a device state")

        output.extend(bitmap)
        tiny_phase = (tiny_phase + tile_bytes) % 1001
        low_phases = [(phase + tile_slots // 64) % p
                      for phase, p in zip(low_phases, WORD_PRIMES)]
    return output


def bitmap_by_multiples(origin, slots):
    """Independent oracle: enumerate ordinary multiples and project to class 30."""
    output = bytearray(slots // 8)
    width = slots // 8 * 30
    for p in PRIMES:
        first = 1 + (-(origin + 1) % p)
        for multiple in range(first, width, p):
            group, position = divmod(multiple, 30)
            index = CLASS_INDEX[position]
            if index >= 0:
                output[group] |= 1 << index
    return output


def max_packed_state(p, wheel, period, phase_bits):
    # For each event, use the earliest class-30 origin strictly after its predecessor.
    previous = p * (wheel[-1] - period)
    maximum = 0
    for phase, multiplier in enumerate(wheel):
        event = p * multiplier
        first_origin = 30 * ((previous + 29) // 30)
        if first_origin < event:
            maximum = max(maximum, (slot(event - first_origin) << phase_bits) | phase)
        previous = event
    return maximum


class TileBitmap(unittest.TestCase):
    def assert_same_bitmap(self, actual, expected):
        self.assertEqual(len(actual), len(expected))
        if actual != expected:
            first = next(i for i, pair in enumerate(zip(actual, expected)) if pair[0] != pair[1])
            self.fail(f"First different 64-bit word: {first // 8}")

    def test_exact_words_with_edges_and_low_word_carry(self):
        slots = 2 * PUBLISHED_SLOTS
        # Force a mark by the recalculated tail at the end of a new tile.
        p = PRIMES[CACHED_PRIMES]
        base = 30 * ((1 << 66) // 30)
        end_of_half_tile = offset(TURING_SLOTS - 1)
        origin = base + 30 * (-(base + end_of_half_tile) * pow(30, -1, p) % p)
        # The second window crosses a 64-bit limb at the first interior boundary.
        carry_origin = 30 * (((1 << 94) + WORD_MODULUS - TURING_SLOTS // 8 * 30) // 30)
        self.assertEqual(len(PRIMES), 7834)
        self.assertEqual((PRIMES[13], PRIMES[560], PRIMES[561]), (59, 4093, 4099))
        self.assertEqual((origin + end_of_half_tile) % p, 0)
        self.assertNotEqual(carry_origin >> 64, (carry_origin + offset(slots - 1)) >> 64)
        for base in (origin, carry_origin):
            with self.subTest(origin=base):
                published = bitmap_by_tiles(base, slots, PUBLISHED_SLOTS, len(PRIMES))
                turing = bitmap_by_tiles(base, slots, TURING_SLOTS, CACHED_PRIMES)
                oracle = bitmap_by_multiples(base, slots)
                self.assert_same_bitmap(turing, published)
                self.assert_same_bitmap(turing, oracle)

    def test_cohorts_preserve_bitmap_destinations(self):
        cohort_slots = 32 * PUBLISHED_SLOTS
        self.assertEqual(cohort_slots, 64 * TURING_SLOTS)
        last_end = 0
        for cohort in range(16):
            for tile in range(64):
                begin = (cohort * cohort_slots + tile * TURING_SLOTS) // 64
                self.assertEqual(begin, last_end)
                last_end = begin + TURING_SLOTS // 64
        self.assertEqual(last_end, (1 << 28) // 64)

    def test_uint16_carry_savings_are_below_the_required_reduction(self):
        dense = sum(max_packed_state(p, EVENT_CLASSES, 210, 6) < 65536 for p in PRIMES[13:561])
        sparse = sum(max_packed_state(p, CLASSES, 30, 3) < 65536 for p in PRIMES[561:])
        self.assertEqual((dense, sparse), (60, 121))
        self.assertLess((13 + dense + sparse) * 2, 99024 - 65536 - TURING_SLOTS // 8)

    def test_staged_cuda_matches_cpu_model_geometry(self):
        directory = Path(__file__).resolve().parent
        files = ("search_worker.cu", "search_pipeline.cuh", "segmented_sieve.cuh")
        with TemporaryDirectory(prefix="bitmap-proof-", dir=directory) as work:
            staging = Path(work)
            for name in files:
                shutil.copyfile(CUDA / name, staging / name)
            runpy.run_path(str(directory / "native_source.py"))["apply_turing_source"](staging)
            worker, pipeline, sieve = (" ".join((staging / name).read_text(encoding="utf-8").split())
                                       for name in files)

        for expression in (
            f"TileSlots = 1u << {TURING_SLOTS.bit_length() - 1};",
            "TileWords = TileSlots / 64;",
            "TileBytes = TileSlots / 8;",
            "CohortSlots = 1u << 24;",
            "TilesPerCohort = CohortSlots / TileSlots;",
            f"CachedRoots = 7834 - {7834 - CACHED_PRIMES};",
            "SharedBudget = 64u << 10;",
            "(pgn_marker::TileSlots / 8) * 30",
        ):
            self.assertTrue(expression in worker, expression)
        for member in ("TileSlots", "TileWords", "CohortSlots", "TilesPerCohort"):
            self.assertTrue(f"pgn_marker::{member}" in pipeline, member)
        self.assertTrue("extern __shared__ uint64_t sh[];" in sieve, "dynamic bitmap storage")
        self.assertTrue("advanceMarkerPhase<1001, pgn_marker::TileSlots / 8>" in sieve, "tiny phase")
        for prime in WORD_PRIMES:
            self.assertTrue(f"advanceMarkerPhase<{prime}, pgn_marker::TileWords>" in sieve, prime)


if __name__ == "__main__":
    unittest.main()
