"""Exercise the OpenCL worker's native wire contract without initializing a device."""

import argparse
from contextlib import contextmanager
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import time


TESTS = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(TESTS.parent / "src/engine/runtime_host"))

from pgn_resident import atomic, frame


BOOT_NONCE = "0123456789abcdef" * 2
JOB_NONCE = "fedcba9876543210" * 2
TIMEOUT = 4.8
CHILD_OPTIONS = {
    "stdout": subprocess.PIPE,
    "stderr": subprocess.PIPE,
    "text": True,
    "encoding": "utf-8",
    "creationflags": getattr(subprocess, "CREATE_NO_WINDOW", 0),
}


def remaining(deadline):
    return max(0, deadline - time.monotonic())


@contextmanager
def owner(worker, directory):
    deadline = time.monotonic() + TIMEOUT
    process = subprocess.Popen(
        [str(worker), "--resident-directory", str(directory), "--resident-nonce", BOOT_NONCE,
         "--version"],
        cwd=directory,
        **CHILD_OPTIONS,
    )
    try:
        yield process, deadline
    finally:
        if process.poll() is None:
            process.kill()
        process.communicate(timeout=1)


def require_receipt(directory, process, deadline, sequence, nonce):
    path = directory / f"{sequence}.done.json"
    while True:
        try:
            receipt = json.loads(path.read_bytes())
            break
        except FileNotFoundError:
            missing = True
        except PermissionError:
            missing = False
        if missing and process.poll() is not None:
            stdout, stderr = process.communicate(timeout=remaining(deadline))
            raise AssertionError(f"Owner exited before receipt {sequence}: {stdout} {stderr}")
        if not remaining(deadline):
            raise AssertionError(f"Resident receipt {sequence} did not become readable")
        time.sleep(0.01)
    assert receipt["schema"] == "SCOUT_RESIDENT_JOB_V1", receipt
    assert type(receipt["sequence"]) is int and receipt["sequence"] == sequence, receipt
    assert receipt["nonce"] == nonce, receipt
    assert type(receipt["pid"]) is int and receipt["pid"] == process.pid, receipt
    assert type(receipt["exit"]) is int and receipt["exit"] == 0, receipt
    assert type(receipt["wall_ns"]) is int and receipt["wall_ns"] >= 0, receipt
    assert type(receipt["cached_device_bytes"]) is int and receipt["cached_device_bytes"] == 0, receipt


def check_invalid_plan(worker):
    result = subprocess.run(
        [str(worker), "--plan", "--start", str(128 << 64), "--length", "4096", "--gap-min", "976",
         "--profile-k", "8"],
        timeout=TIMEOUT,
        **CHILD_OPTIONS,
    )
    assert result.returncode == 1, (result.returncode, result.stdout, result.stderr)
    plan = json.loads(result.stdout)
    assert plan["schema"] == "pgn-memory-plan-1", plan
    assert plan["gap_runtime_schema"] == "PGN_NATIVE_GAP_RUNTIME_V1", plan
    assert plan["build_arch"] == 0 and plan["profile_k"] == 8, plan
    assert plan["range_valid"] is False and plan["fits"] is False, plan
    assert plan["gap_min"] == 976 and int(plan["high_word"]) == 128, plan


def check_success(worker, directory):
    with owner(worker, directory) as (process, deadline):
        require_receipt(directory, process, deadline, 0, BOOT_NONCE)
        atomic(directory / "1.args", frame(["--version"], JOB_NONCE))
        require_receipt(directory, process, deadline, 1, JOB_NONCE)
        atomic(directory / "shutdown", b"")
        stdout, stderr = process.communicate(timeout=remaining(deadline))
        assert process.returncode == 0, (process.returncode, stdout, stderr)
        lines = stdout.splitlines()
        assert len(lines) == 2 and lines[0] and lines[0] == lines[1], stdout


def check_refusal(worker, directory, request, diagnostic):
    with owner(worker, directory) as (process, deadline):
        require_receipt(directory, process, deadline, 0, BOOT_NONCE)
        atomic(directory / "1.args", request)
        stdout, stderr = process.communicate(timeout=remaining(deadline))
        assert process.returncode != 0, (stdout, stderr)
        assert diagnostic in stderr, stderr
        assert not (directory / "1.done.json").exists()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("worker", type=Path)
    worker = parser.parse_args().worker.resolve(strict=True)
    check_invalid_plan(worker)
    with TemporaryDirectory(prefix="opencl_resident_", dir=TESTS) as temporary:
        directory = Path(temporary)
        success = directory / "résident-試験"
        for folder in (success, directory / "forbidden", directory / "malformed"):
            folder.mkdir()
        check_success(worker, success)
        check_refusal(worker, directory / "forbidden",
                      frame(["--resident-nonce", JOB_NONCE], JOB_NONCE), "Unsupported command")
        check_refusal(worker, directory / "malformed", b"PGNJOB1", "Invalid resident frame")
    print("The native plan refusal, two bound resident receipts, shutdown, and protocol refusals passed.")


if __name__ == "__main__":
    main()
