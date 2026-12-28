"""Compare ordered gaps on one OpenCL GPU with the CPU reference."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import time


RANGE_LENGTH = 1 << 20
KNOWN_GAP = ("150034613206400187773", "150034613206400188993")
GPU_GAP = re.compile(r"^\[phase0-gpu\] GAP .*\blower=(\d+) upper=(\d+) ")
GPU_TIMING = re.compile(r"^Dispatches (\d+), longest (\d+(?:\.\d+)?) ms", re.MULTILINE)
GPU_COUNTS = re.compile(r"^Base-2 walk tests (\d+), jumps (\d+),", re.MULTILINE)


def run_worker(command, gpu=False, cache_dir=None):
    options = {
        "capture_output": True,
        "text": True,
        "timeout": 4.8,
        "creationflags": getattr(subprocess, "CREATE_NO_WINDOW", 0),
    }
    if gpu:
        options["env"] = {**os.environ, "NEO_CACHE_PERSISTENT": "0"}
        if cache_dir is not None:
            options["env"].update(NEO_CACHE_PERSISTENT="1", NEO_CACHE_DIR=str(cache_dir))
    try:
        result = subprocess.run(command, **options)
    finally:
        if gpu:
            time.sleep(2)
    if result.returncode:
        detail = result.stderr.strip() or result.stdout.strip()
        raise RuntimeError(f"Worker exited {result.returncode}: {detail}")
    return result


def compare(worker, device, start, length, threshold, audit_sm, expected, cache_dir,
            check_counts=True, walk_parts=False):
    common = [str(worker), "--range", str(start), str(length), "--gap-min", str(threshold),
              "--emit-min-gap", str(threshold), "--audit-sm", str(audit_sm), "--descriptor-blocks", "8"]
    cpu = run_worker(common + ["--self-test"])
    cpu_result = json.loads(cpu.stdout)
    reference = [tuple(row) for row in cpu_result["gaps"]]
    if expected is not None and reference != expected:
        raise AssertionError(f"CPU did not return the known gap: {reference}")

    gpu_options = ["--device", device, "--time", "--guard-dispatch"]
    if walk_parts:
        gpu_options.append("--walk-parts")
    gpu = run_worker(common + gpu_options, gpu=True, cache_dir=cache_dir)
    timing = GPU_TIMING.search(gpu.stderr)
    if timing is None or int(timing[1]) == 0:
        raise RuntimeError(f"Missing GPU event timing: {gpu.stderr.strip()}")
    longest = float(timing[2])
    if longest >= 50:
        raise RuntimeError(f"GPU launch reached the 50 ms limit: {longest:.3f} ms")

    actual = []
    for line in gpu.stdout.splitlines():
        gap = GPU_GAP.match(line)
        if gap is None:
            raise RuntimeError(f"Unexpected GPU output: {line}")
        actual.append(gap.groups())
    if actual != reference:
        raise AssertionError(f"CPU gaps {reference} differ from GPU gaps {actual}")
    if check_counts:
        counts = GPU_COUNTS.search(gpu.stderr)
        if counts is None:
            raise RuntimeError(f"Missing GPU walk counters: {gpu.stderr.strip()}")
        cpu_counts = cpu_result["base2_tests"], cpu_result["jumps"]
        gpu_counts = tuple(map(int, counts.groups()))
        if gpu_counts != cpu_counts:
            raise AssertionError(f"GPU tests and jumps {gpu_counts} differ from CPU {cpu_counts}")
    print(f"{start} + {length}: {len(actual)} gaps, {timing[1]} dispatches, "
          f"longest {longest:.3f} ms", flush=True)
    return len(actual), longest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("worker", type=Path)
    parser.add_argument("--device", required=True, help="Exact OpenCL device name or device index")
    parser.add_argument("--audit-sm", type=int, default=1)
    parser.add_argument("--cache-dir", type=Path, help="Existing directory for the Intel compiler cache")
    parser.add_argument("--known-gap", action="store_true", help="Also exercise an unclipped physical block")
    parser.add_argument("--walk-parts", action="store_true", help="Force the resumable walk on the fixtures")
    parser.add_argument("--summary", action="store_true", help="Print matched gaps and the longest dispatch")
    args = parser.parse_args()
    worker = args.worker.resolve(strict=True)
    cache_dir = args.cache_dir.resolve(strict=True) if args.cache_dir is not None else None
    if cache_dir is not None and not cache_dir.is_dir():
        parser.error("The compiler cache path must be a directory")

    # Near a low-word boundary, the native planner clips the physical tail.
    tiny_start = (9 << 64) - 8191
    cases = [(tiny_start, 1, 300, None, True), (tiny_start, 4096, 300, None, True)]
    for index in range(10):
        boundary = (9 + index % 7) << 64
        distance = (2 + 3 * (index // 7)) * RANGE_LENGTH + 17 * index + 1
        cases.append((boundary - distance, RANGE_LENGTH, 300, None, True))
    if args.known_gap:
        # The GPU walks through the padded block beyond the CPU's clipped search end.
        cases.append((150034613206400186773, 4097, 1220, [KNOWN_GAP], False))

    matched_gaps = 0
    peak_ms = 0.0
    for start, length, threshold, expected, check_counts in cases:
        try:
            gaps, longest = compare(worker, args.device, start, length, threshold, args.audit_sm,
                                    expected, cache_dir, check_counts=check_counts,
                                    walk_parts=args.walk_parts)
        except (AssertionError, OSError, RuntimeError, subprocess.TimeoutExpired) as error:
            parser.exit(1, f"{start} + {length}: {error}\n")
        if length == RANGE_LENGTH:
            matched_gaps += gaps
        peak_ms = max(peak_ms, longest)
    try:
        # 82 SMs on this clipped range leave a large remainder in the last logical job.
        _, tail_peak = compare(worker, args.device, (9 << 64) - 2 * RANGE_LENGTH - 1,
                               RANGE_LENGTH, 300, 82, None, cache_dir, walk_parts=args.walk_parts)
    except (AssertionError, OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"Resumed tail: {error}\n")
    print("Ordered gaps and walk counters matched on all 10 full-size CPU/OpenCL cases.")
    if args.summary:
        print(f"{matched_gaps} matched gaps on the 10 ranges, "
              f"longest dispatch across all GPU runs {max(peak_ms, tail_peak):.3f} ms.")


if __name__ == "__main__":
    main()
