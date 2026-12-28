"""Measure bounded dispatches of the real OpenCL prime-gap worker."""

import argparse
import csv
import math
from pathlib import Path
import re
import subprocess
from typing import NamedTuple

from test_opencl_device import GPU_COUNTS, GPU_GAP, GPU_TIMING, run_worker


REFERENCE_START = 150034613206400186773
BOUNDARY = 9 << 64
SWEEP_GROUPS = (1, 8, 32, 64, 128, 256)
TRACE_HEADER = "stage,groups,lanes,ms,idle_ms,tests"
WALL = re.compile(r"^Wall ([\d.]+) ms", re.MULTILINE)
PHYSICAL = re.compile(r"^Physical sieve span (\d+) integers$", re.MULTILINE)


class Dispatch(NamedTuple):
    stage: str
    groups: int
    lanes: int
    ms: float
    idle_ms: float
    tests: int


def parse_trace(stderr, expected_dispatches):
    _, header, data = stderr.partition(TRACE_HEADER + "\n")
    if not header:
        raise RuntimeError("Missing dispatch trace")
    result = []
    for stage, groups, lanes, ms, idle, tests in csv.reader(data.splitlines()):
        row = Dispatch(stage, int(groups), int(lanes), float(ms), float(idle), int(tests))
        if (row.stage not in ("local", "large", "walk", "tail") or row.groups <= 0 or
                row.lanes < row.groups or not 0 <= row.ms < 50 or
                not math.isfinite(row.idle_ms) or row.idle_ms < 0 or row.tests < 0):
            raise RuntimeError(f"Invalid dispatch trace row: {row}")
        result.append(row)
    if len(result) != expected_dispatches:
        raise RuntimeError(f"Trace has {len(result)} rows for {expected_dispatches} dispatches")
    return result


def measure(args, label, start, length, threshold, audit_sm, walk_groups=None):
    print(f"{label}: {start} + {length} integers", flush=True)
    command = [str(args.worker), "--range", str(start), str(length), "--gap-min", str(threshold),
               "--emit-min-gap", str(threshold), "--audit-sm", str(audit_sm), "--descriptor-blocks",
               str(args.descriptor_blocks), "--device", args.device,
               "--trace-lanes" if args.trace_lanes else "--trace-dispatch"]
    if args.sieve_local_limit is not None:
        command.extend(("--sieve-local-limit", str(args.sieve_local_limit)))
    if walk_groups is not None:
        command.extend(("--walk-groups", str(walk_groups)))
    worker = run_worker(command, gpu=True, cache_dir=args.cache_dir)
    if args.raw:
        print(worker.stderr, end="")
    timing = GPU_TIMING.search(worker.stderr)
    counters = GPU_COUNTS.search(worker.stderr)
    wall = WALL.search(worker.stderr)
    span = PHYSICAL.search(worker.stderr)
    if not (timing and counters and wall and span):
        raise RuntimeError(f"Missing worker measurements: {worker.stderr.strip()}")
    count, longest = int(timing[1]), float(timing[2])
    if count == 0 or longest >= 50:
        raise RuntimeError(f"Invalid launch summary: {count} dispatches, longest {longest:.3f} ms")
    tests, jumps = map(int, counters.groups())
    rows = parse_trace(worker.stderr, count)
    if sum(row.tests for row in rows) != tests:
        raise RuntimeError("The trace and worker disagree on the number of primality tests")
    walk = [row for row in rows if row.stage == "walk"]
    if walk_groups is not None and (not walk or max(row.groups for row in walk) != walk_groups):
        raise RuntimeError(f"The real walk did not dispatch {walk_groups} groups")
    gaps = []
    for line in worker.stdout.splitlines():
        gap = GPU_GAP.match(line)
        if gap is None:
            raise RuntimeError(f"Unexpected worker output: {line}")
        gaps.append(gap.groups())

    physical = int(span[1])
    wall_ms = float(wall[1])
    if wall_ms <= 0 or physical < length:
        raise RuntimeError(f"Invalid worker span or duration: {physical} integers, {wall_ms} ms")
    print(f"  Wall {wall_ms:.3f} ms, {length / wall_ms / 1e6:.3f} G integers/s, "
          f"{physical} physical sieve integers, {len(gaps)} gaps, {tests} tests, {jumps} jumps, "
          f"longest {longest:.3f} ms")
    for stage in ("local", "large", "walk", "tail"):
        stage_rows = [row for row in rows if row.stage == stage]
        if not stage_rows:
            continue
        gpu_ms = sum(row.ms for row in stage_rows)
        idle_ms = sum(row.idle_ms for row in stage_rows)
        groups = [row.groups for row in stage_rows]
        lanes = max(row.lanes for row in stage_rows)
        rate = 1000 * sum(row.tests for row in stage_rows) / gpu_ms if gpu_ms else 0.0
        print(f"  {stage}: {len(stage_rows)} dispatches, {min(groups)}–{max(groups)} groups, "
              f"up to {lanes} lanes, {gpu_ms:.3f} GPU ms, {idle_ms:.3f} idle ms, "
              f"{1000 * gpu_ms / sum(groups):.3f} dispatch us/group, {rate:.0f} tests/s")
    return gaps, tests, jumps, physical


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("worker", type=Path)
    parser.add_argument("--device", required=True, help="Exact OpenCL device name or device index")
    parser.add_argument("--cache-dir", type=Path, help="Existing Intel compiler cache directory in the worktree")
    parser.add_argument("--steady", action="store_true", help="Measure the 8-billion-integer range after the probe")
    parser.add_argument("--steady-length", type=int, default=8_000_000_000)
    parser.add_argument("--descriptor-blocks", type=int, choices=(8, 16, 32, 64), default=64)
    parser.add_argument("--sieve-local-limit", type=int)
    parser.add_argument("--trace-lanes", action="store_true", help="Instrument resumed Iris Xe subgroups")
    parser.add_argument("--raw", action="store_true", help="Print the raw worker trace")
    args = parser.parse_args()
    try:
        args.worker = args.worker.resolve(strict=True)
        if args.cache_dir is not None:
            args.cache_dir = args.cache_dir.resolve(strict=True)
            worktree = Path(__file__).resolve().parents[1]
            if not args.cache_dir.is_dir() or not args.cache_dir.is_relative_to(worktree):
                raise RuntimeError("The cache directory must be inside the worktree")
        measure(args, "Probe", BOUNDARY - 8191, 1, 300, 1)
        if args.steady:
            measure(args, "Steady state", REFERENCE_START, args.steady_length, 960, 82)
            return
        measure(args, "Production trace", REFERENCE_START, 1_006_632_960, 960, 82)
        reference = None
        # 8192 jobs, about 261 class-30 slots a job and 256 groups of 32 lanes.
        for groups in SWEEP_GROUPS:
            result = measure(args, f"Walk with {groups} groups per dispatch",
                             BOUNDARY - 64_000_001, 8_000_000, 300, 8, walk_groups=groups)
            if reference is None:
                reference = result
            elif result != reference:
                raise RuntimeError(f"The {groups}-group search changed the gaps, counters or sieve span")
    except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
