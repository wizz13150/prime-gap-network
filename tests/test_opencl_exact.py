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
SIEVE_LIMIT = 4093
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
    for offset, n in enumerate(range(start, start + length)):
        word, bit = divmod(offset, 32)
        if any(n % p == 0 for p in SMALL_PRIMES):
            sieve[word] |= 1 << bit
        if is_prime(n):
            bitmap[word] |= 1 << bit
            primes.append(n)

    qualifying = [(a, b) for a, b in zip(primes, primes[1:]) if b - a >= threshold]
    return {
        "schema": "PGN_OPENCL_PROTOTYPE_V1",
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


def run_fixture(worker, start, length, threshold=None, emit=None):
    command = [str(worker), "--self-test", "--range", str(start), str(length)]
    if threshold is not None:
        command.extend(("--gap-min", str(threshold)))
    if emit is not None:
        command.extend(("--emit-min-gap", str(emit)))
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
    cases = (
        ("default threshold", GAP_LEFT, width + 1, None, None),
        ("threshold equality", GAP_LEFT, width + 1, width, width),
        ("separate emit threshold", GAP_LEFT, width + 1, width, width + 1),
        ("right endpoint excluded", GAP_LEFT, width, width, width),
        ("left endpoint excluded", GAP_LEFT + 1, width, width, width),
        ("two-word carry and chunk seam", (12 << 64) - 257, 835, 30, 30),
        ("lower supported bound", 148_000_000_000_000_000_000, 67, 30, 90),
        ("upper supported bound", 294_999_999_999_999_999_934, 67, 30, 30),
    )
    for name, start, length, threshold, emit in cases:
        minimum = 960 if threshold is None else threshold
        expected = expected_result(start, length, minimum, minimum if emit is None else emit)
        actual = run_fixture(worker, start, length, threshold, emit)
        try:
            compare(actual, expected)
        except AssertionError as error:
            raise AssertionError(f"{name}: {error}") from error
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
