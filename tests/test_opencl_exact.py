"""Compare the worker's CPU fixture with exact Python-integer arithmetic."""

import argparse
import json
import math
from pathlib import Path
import subprocess


# Sorenson and Webster, Theorem 1.1 (https://doi.org/10.1090/mcom/3134).
# This is the least strong pseudoprime to the first twelve prime bases.
MR_BOUND = 318_665_857_834_031_151_167_461
MR_BASES = (2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37)
SIEVE_LIMIT = 65521
SMALL_PRIMES = tuple(
    n for n in range(2, SIEVE_LIMIT + 1)
    if all(n % d for d in range(2, math.isqrt(n) + 1))
)
GAP_LEFT = 150_034_613_206_400_187_773
GAP_RIGHT = 150_034_613_206_400_188_993


def is_prime(n):
    if n >= MR_BOUND:
        raise ValueError(f"Primality oracle range exceeded at {n}")
    if n < 2 or any(n % p == 0 for p in MR_BASES):
        return n in MR_BASES

    odd_part = n - 1
    shifts = 0
    while odd_part % 2 == 0:
        odd_part //= 2
        shifts += 1
    for base in MR_BASES:
        value = pow(base, odd_part, n)
        if value in (1, n - 1):
            continue
        for _ in range(shifts - 1):
            value = pow(value, 2, n)
            if value == n - 1:
                break
        else:
            return False
    return True


def expected_result(start, length, threshold, emit):
    bitmap = [0] * ((length + 31) // 32)
    sieve = bitmap.copy()
    primes = []
    for prime in SMALL_PRIMES:
        for offset in range((-start) % prime, length, prime):
            word, bit = divmod(offset, 32)
            sieve[word] |= 1 << bit
    for offset, n in enumerate(range(start, start + length)):
        word, bit = divmod(offset, 32)
        if not ((sieve[word] >> bit) & 1) and is_prime(n):
            bitmap[word] |= 1 << bit
            primes.append(n)

    qualifying = [(a, b) for a, b in zip(primes, primes[1:]) if b - a >= threshold]
    return {
        "schema": "PGN_OPENCL_V2",
        "start": str(start),
        "length": length,
        "positions": length,
        "threshold": threshold,
        "emit_threshold": emit,
        "sieve_limit": SIEVE_LIMIT,
        "gap_count": len(qualifying),
        "bitmap": bitmap,
        "sieve": sieve,
        "gaps": [[str(a), str(b)] for a, b in qualifying if b - a >= emit],
    }


def compare(actual, expected):
    for field, value in expected.items():
        if actual[field] != value:
            raise AssertionError(f"{field} differs")


def require_rejection(actual, expected, field, corrupt):
    altered = {**actual, field: corrupt}
    try:
        compare(altered, expected)
    except AssertionError as error:
        if str(error) != f"{field} differs":
            raise
    else:
        raise AssertionError(f"Injected {field} fault was accepted")


def run_fixture(worker, start, length, threshold=None, emit=None, cut=None):
    command = [str(worker), "--self-test", "--range", str(start), str(length)]
    if threshold is not None:
        command.extend(("--gap-min", str(threshold)))
    if emit is not None:
        command.extend(("--emit-min-gap", str(emit)))
    if cut is not None:
        command.extend(("--fixture-cut", str(cut)))
    process = subprocess.run(command, capture_output=True, text=True, timeout=30)
    if process.returncode:
        raise RuntimeError(f"{worker.name} exited {process.returncode}: {process.stderr.strip()}")
    return json.loads(process.stdout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("worker", type=Path, help="Path to prime-gap-worker-opencl")
    worker = parser.parse_args().worker.resolve()

    # The first gap begins at the piece start and ends at its last integer.
    width = GAP_RIGHT - GAP_LEFT
    # Published native fixture from tests/test_cpu_composite_overlay.py.
    split_prime = 2_142_738_313 * 74_995_840_921
    split_left, split_right = 160_696_461_657_079_905_863, 160_696_461_657_079_906_819
    if not (split_prime % 8 == 1 and pow(2, (split_prime - 1) // 2, split_prime) == 1):
        raise AssertionError("Split fixture must pass CUDA's base-2 Euler screen")
    if is_prime(split_prime) or max(split_prime - split_left, split_right - split_prime) >= 900:
        raise AssertionError("Split fixture must hide the 956 gap from the Euler walk")
    tile_span = 573_300
    segment_span = 860_160
    tile_edge = (GAP_LEFT // 420 + 1) * 420
    cases = (
        ("default threshold", GAP_LEFT, width + 1, None, None),
        ("threshold equality", GAP_LEFT, width + 1, width, width),
        ("separate emit threshold", GAP_LEFT, width + 1, width, width + 1),
        ("right endpoint excluded", GAP_LEFT, width, width, width),
        ("left endpoint excluded", GAP_LEFT + 1, width, width, width),
        ("two-word carry and chunk seam", (12 << 64) - 257, 835, 30, 30),
        ("lower supported bound", 148_000_000_000_000_000_000, 67, 30, 90),
        ("upper supported bound", 294_999_999_999_999_999_934, 67, 30, 30),
        ("base-2 pseudoprime", split_left, 957, 900, 900),
        ("base-2 pseudoprime across lots", split_left, 957, 900, 900, 83),
        ("empty slices and batch seams", GAP_LEFT - 1, width + 2, width, width, 59),
        ("large-prime segment seam", tile_edge - segment_span, segment_span + 1240, width, width),
        ("tile seam inside known gap", tile_edge - tile_span, tile_span + 1240, width, width),
        ("three-word Proth prime", 73_786_975_753_672_327_169 - 17, 91, 30, 30),
    )
    for name, start, length, threshold, emit, *cuts in cases:
        minimum = 960 if threshold is None else threshold
        expected = expected_result(start, length, minimum, minimum if emit is None else emit)
        actual = run_fixture(worker, start, length, threshold, emit, *cuts)
        try:
            compare(actual, expected)
        except AssertionError as error:
            raise AssertionError(f"{name}: {error}") from error
        if name.startswith("base-2 pseudoprime") and actual["gaps"] != [[str(split_left), str(split_right)]]:
            raise AssertionError("The base-2 split hid a proven 956 gap")
        if name == "default threshold":
            if expected["gaps"] != [[str(GAP_LEFT), str(GAP_RIGHT)]]:
                raise AssertionError("Oracle fixture does not contain its known 1220 gap")
            require_rejection(actual, expected, "gaps", actual["gaps"][1:])
            bitmap = actual["bitmap"].copy()
            bitmap[0] ^= 1
            require_rejection(actual, expected, "bitmap", bitmap)
    print(f"{len(cases)} CPU fixtures matched both bitmaps and ordered gaps; rejected 2 injected faults")


if __name__ == "__main__":
    main()
