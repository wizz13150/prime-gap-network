"""Check both OpenCL arithmetic paths with an independent Python-integer oracle."""

import argparse
import json
from pathlib import Path
import subprocess


# Sorenson and Webster, Theorem 1.1 (https://doi.org/10.1090/mcom/3134).
# This is the least strong pseudoprime to the first twelve prime bases.
MR_BOUND = 318_665_857_834_031_151_167_461
MR_BASES = (2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37)
SIEVE_LIMIT = 80_000
GAP_LEFT = 150_034_613_206_400_187_773
GAP_RIGHT = 150_034_613_206_400_188_993
SPLIT_LEFT = 160_696_461_657_079_905_863
SPLIT_POINT = 160_696_461_657_079_906_273
SPLIT_RIGHT = 160_696_461_657_079_906_819


def small_primes(limit):
    flags = bytearray(b"\x01") * (limit + 1)
    flags[:2] = b"\x00\x00"
    for candidate in range(2, limit + 1):
        if flags[candidate]:
            yield candidate
            for multiple in range(candidate * candidate, limit + 1, candidate):
                flags[multiple] = 0


SMALL_PRIMES = tuple(small_primes(SIEVE_LIMIT))


def euler2(n):
    return pow(2, (n - 1) // 2, n) == (1 if n % 8 in (1, 7) else n - 1)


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


def expected_result(start, length, threshold, emit, cut=None):
    bitmap = [0] * ((length + 31) // 32)
    sieve = bitmap.copy()
    screened = []
    for prime in SMALL_PRIMES:
        for offset in range((-start) % prime, length, prime):
            word, bit = divmod(offset, 32)
            sieve[word] |= 1 << bit
    for offset, n in enumerate(range(start, start + length)):
        word, bit = divmod(offset, 32)
        if sieve[word] >> bit & 1:
            continue
        if euler2(n):
            screened.append(n)
        if is_prime(n):
            bitmap[word] |= 1 << bit

    origin = start - start % 30
    qualifying = []
    for lower, upper in zip(screened, screened[1:]):
        if upper - lower < threshold:
            continue
        if cut is not None and (upper - origin) // cut > (lower - origin) // cut + 1:
            continue
        if not is_prime(lower) or not is_prime(upper):
            raise AssertionError(f"Fixture is expected to be refused at {lower}, {upper}")
        qualifying.append((lower, upper))
    return {
        "schema": "PGN_OPENCL_V2",
        "start": str(start),
        "length": length,
        "positions": length,
        "threshold": threshold,
        "emit_threshold": emit,
        "sieve_limit": SIEVE_LIMIT,
        "gap_count": len(qualifying),
        "extra_base_tests": 0,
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


def run_fixture(worker, radix, start, length, threshold=None, emit=None, cut=None, audit_sm=None):
    command = [str(worker), "--self-test", "--radix", str(radix), "--range", str(start), str(length)]
    if threshold is not None:
        command.extend(("--gap-min", str(threshold)))
    if emit is not None:
        command.extend(("--emit-min-gap", str(emit)))
    if cut is not None:
        command.extend(("--fixture-cut", str(cut)))
    if audit_sm is not None:
        command.extend(("--audit-sm", str(audit_sm)))
    return subprocess.run(command, capture_output=True, text=True, timeout=30)


def result_json(worker, process):
    if process.returncode:
        raise RuntimeError(f"{worker.name} exited {process.returncode}: {process.stderr.strip()}")
    return json.loads(process.stdout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("worker", type=Path, help="Path to prime-gap-worker-opencl")
    worker = parser.parse_args().worker.resolve()

    width = GAP_RIGHT - GAP_LEFT
    # Published native fixture from tests/test_incident_20261208_APS.py.
    if SPLIT_POINT != 2_142_738_313 * 74_995_840_921 or not euler2(SPLIT_POINT) or is_prime(SPLIT_POINT):
        raise AssertionError("The known split point must be composite and pass the base-2 screen")
    if max(SPLIT_POINT - SPLIT_LEFT, SPLIT_RIGHT - SPLIT_POINT) >= 900:
        raise AssertionError("The known split must hide the 956 gap at threshold 900")
    tile_span = 573_300
    segment_span = 860_160
    tile_edge = (GAP_LEFT // 420 + 1) * 420
    split_length = SPLIT_RIGHT - SPLIT_LEFT + 1
    cases = (
        ("default threshold", GAP_LEFT, width + 1, None, None),
        ("threshold equality", GAP_LEFT, width + 1, width, width),
        ("separate emit threshold", GAP_LEFT, width + 1, width, width + 1),
        ("right endpoint excluded", GAP_LEFT, width, width, width),
        ("left endpoint excluded", GAP_LEFT + 1, width, width, width),
        ("lower side of a low-word boundary", (12 << 64) - 257, 257, 30, 30),
        ("upper side of a low-word boundary", (12 << 64) + 30, 555, 30, 30),
        ("lower supported bound", 148_000_000_000_000_000_000, 67, 30, 90),
        ("upper supported bound", 294_999_999_999_999_999_934, 67, 30, 30),
        ("base-2 split at 900", SPLIT_LEFT, split_length, 900, 900),
        ("base-2 split at 954", SPLIT_LEFT, split_length, 954, 954, 600, 1),
        ("lower endpoint owns the gap across a piece", GAP_LEFT - 200, width + 201, width, width, 900, 1),
        ("large-prime segment seam", tile_edge - segment_span, segment_span + 1240, width, width),
        ("tile seam inside known gap", tile_edge - tile_span, tile_span + 1240, width, width),
        ("first admitted low-word window", (1 << 66) + 26, 91, 30, 30),
        ("below 2^68", (1 << 68) - 614, 614, 30, 30),
        ("above 2^68", (1 << 68) + 30, 612, 30, 30),
        ("below 2^69", (1 << 69) - 614, 614, 30, 30),
        ("above 2^69", (1 << 69) + 30, 612, 30, 30),
        ("below 2^70", (1 << 70) - 614, 614, 30, 30),
        ("above 2^70", (1 << 70) + 30, 612, 30, 30),
    )
    for name, start, length, threshold, emit, *geometry in cases:
        minimum = 960 if threshold is None else threshold
        cut = geometry[0] if geometry else None
        expected = expected_result(start, length, minimum, minimum if emit is None else emit, cut)
        for radix in (24, 32):
            try:
                process = run_fixture(worker, radix, start, length, threshold, emit, *geometry)
                actual = result_json(worker, process)
                compare(actual, expected)
                if name.startswith("base-2 split") and actual["gaps"]:
                    raise AssertionError("reported the gap that CUDA omits")
                if name in ("default threshold", "lower endpoint owns the gap across a piece"):
                    if expected["gaps"] != [[str(GAP_LEFT), str(GAP_RIGHT)]]:
                        raise AssertionError("oracle fixture does not contain its known 1220 gap")
                if name == "default threshold":
                    if actual["base2_tests"] <= 0 or actual["operations"]["montgomery_squares"] <= 0:
                        raise AssertionError("missing candidate-work counters")
                    require_rejection(actual, expected, "gaps", actual["gaps"][1:])
                    bitmap = actual["bitmap"].copy()
                    bitmap[0] ^= 1
                    require_rejection(actual, expected, "bitmap", bitmap)
            except (AssertionError, KeyError, RuntimeError) as error:
                raise AssertionError(f"radix {radix}, {name}: {error}") from error

    for radix in (24, 32):
        rejected = run_fixture(worker, radix, SPLIT_LEFT, split_length, 546, 900)
        if rejected.returncode == 0 or rejected.stdout.strip() or not rejected.stderr.strip():
            raise AssertionError(f"radix {radix}: expected refusal before output below emit threshold")
        crossing = run_fixture(worker, radix, (12 << 64) - 1, 2)
        if crossing.returncode == 0 or crossing.stdout.strip():
            raise AssertionError(f"radix {radix}: accepted a range crossing a low-word boundary")
    print(f"{len(cases)} CPU fixtures per radix matched both bitmaps and ordered gaps. "
          "Each radix also rejected the split endpoint, the low-word crossing and two injected faults.")


if __name__ == "__main__":
    main()
