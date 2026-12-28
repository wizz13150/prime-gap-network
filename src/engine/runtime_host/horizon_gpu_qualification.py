"""Finite, cached 3090 reference comparison for OpenCL and Turing."""

from dataclasses import dataclass
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import time

from pgn_native_contract import opencl_identity
from pgn_session import SessionControllerLock, atomic_bytes


TICKET_POSITIONS = 250_000_000_000_000
SUITE_TIMEOUT_SECONDS = 120
SOURCE_SHA256 = "beeb0a7949cfc30af299c359e609e7ac972543c61cd073d0f545df7c3380a500"
FIXTURE_SHA256 = "c8c4059f52525cd4d3004cc3b4cefa72ff66fdaf2411a0adc8df422a7a2028de"
GAP_MIN = 976
# Start, length, and complete (lower, gap) rows for both endpoints in range.
FIXTURES = (
    (148782752793999999990, 32_212_254_720, (
        (148782752795802642917, 992), (148782752818569235361, 1010),
    )),
    (148782787474999999980, 193_273_528_320, (
        (148782787484785802869, 1132), (148782787636504689179, 1124),
    )),
    (148782952999999999980, 64_424_509_440, ()),
    (148782976324999999980, 32_212_254_720, (
        (148782976329678901921, 1260), (148782976347081170317, 1006),
    )),
    (148782779121115313000, 8192, ((148782779121115316491, 976),)),
)
TIMED_POSITIONS = sum(length for _, length, _ in FIXTURES[:-1])
SCHEMA = "PGN_GPU_QUALIFICATION_V1"
MAX_OUTPUT = 2 * 1024 * 1024
MAX_CACHE = 4096

_GAP_PREFIX = b"[phase0-gpu] GAP"
_COUNTER_PREFIX = b"[pgn-counters]"
_SUMMARY_PREFIX = b"[phase0-gpu] gaps reported="
_END = b"[phase0-gpu] --- end ---"
_GAP = re.compile(
    rb"\[phase0-gpu\] GAP merit=[0-9.eE+\-]+ gap=(\d{1,10}) lower=(\d{1,29}) upper=(\d{1,29}) "
    rb"verified=1(?: .*)?"
)
_COUNTERS = re.compile(
    rb"\[pgn-counters\] time_ns=\d{1,20} positions=(\d{1,20}) gaps=(\d{1,20}) tests=(\d{1,20}) "
    rb"batches=(\d{1,20}) processed_gaps=(\d{1,20}) emitted_gaps=(\d{1,20})"
)
_SUMMARY = re.compile(rb"\[phase0-gpu\] gaps reported=(\d{1,20}) verification_failures=0 records_new=0")


class QualificationError(RuntimeError):
    """The selected GPU cannot be admitted to ticket computation."""


@dataclass(frozen=True)
class Qualification:
    sample_positions: int
    sample_seconds: float

    def ticket_seconds(self, positions=TICKET_POSITIONS):
        if type(positions) is not int or not 0 < positions <= TICKET_POSITIONS:
            raise ValueError("Invalid position count for GPU ticket timing")
        return self.sample_seconds * (positions / self.sample_positions)

    def require_deadline(self, seconds, *, positions=TICKET_POSITIONS):
        if type(seconds) not in (int, float) or not 0 < seconds <= (1 << 32):
            raise QualificationError("GPU admission requires a ticket deadline in seconds")
        estimate = self.ticket_seconds(positions)
        if estimate >= seconds:
            raise QualificationError(
                f"GPU qualification measured {self.sample_seconds:.3f} s for {self.sample_positions:,} positions. "
                f"The estimated ticket time is {estimate:.1f} s and the deadline is {seconds:.1f} s."
            )


def _encoded(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False).encode("ascii")


def _digest(value):
    return sha256(_encoded(value)).hexdigest()


def _check_output(output, start, length, expected):
    if type(output) is not bytes or len(output) > MAX_OUTPUT:
        raise QualificationError("Native GPU output is invalid or exceeds its byte budget")
    rows = []
    positions = tests = batches = 0
    summary = None
    finished = False
    for line in output.splitlines():
        if line.startswith(_GAP_PREFIX):
            match = _GAP.fullmatch(line)
            if not match or summary is not None:
                raise QualificationError("Native GPU emitted an invalid gap row")
            gap, lower, upper = map(int, match.groups())
            if not (gap >= GAP_MIN and start <= lower < upper < start + length and upper - lower == gap):
                raise QualificationError("Native GPU emitted a gap outside the reference range or threshold")
            rows.append((lower, gap))
        elif line.startswith(_COUNTER_PREFIX):
            match = _COUNTERS.fullmatch(line)
            if not match or summary is not None:
                raise QualificationError("Native GPU emitted invalid progress counters")
            covered, gaps, count, pages, processed, emitted = map(int, match.groups())
            if not (positions < covered <= length and count >= tests and pages == batches + 1
                    and gaps == processed == emitted == len(rows)):
                raise QualificationError("Native GPU progress counters disagree with the reported work")
            positions, tests, batches = covered, count, pages
        elif line.startswith(_SUMMARY_PREFIX):
            match = _SUMMARY.fullmatch(line)
            if not match or summary is not None:
                raise QualificationError("Native GPU did not report a clean result")
            summary = int(match[1])
        elif line == _END:
            if summary is None or finished:
                raise QualificationError("Native GPU output has an invalid completion marker")
            finished = True

    if not finished or positions != length or not tests or summary != len(rows):
        raise QualificationError("Native GPU did not complete the exact reference range and counts")
    # CUDA's work-items can publish rows in completion order within a descriptor.
    if tuple(sorted(rows)) != expected:
        raise QualificationError(f"GPU gaps differ from the 3090 reference (expected {len(expected)}, got {len(rows)})")


def _measure(run, clock):
    deadline = clock() + SUITE_TIMEOUT_SECONDS
    sample_seconds = 0.0
    for index, (start, length, expected) in enumerate(FIXTURES):
        before = clock()
        try:
            if before >= deadline:
                raise TimeoutError
            output = run(start, length, GAP_MIN, deadline - before)
            after = clock()
            if after > deadline:
                raise TimeoutError
            elapsed = after - before
            if not 0 < elapsed <= SUITE_TIMEOUT_SECONDS:
                raise QualificationError("GPU reference range has no valid elapsed time")
            _check_output(output, start, length, expected)
        except (TimeoutError, subprocess.TimeoutExpired) as error:
            raise QualificationError(f"GPU qualification exceeded {SUITE_TIMEOUT_SECONDS} seconds") from error
        except QualificationError as error:
            raise QualificationError(f"GPU qualification at {start}: {error}") from error
        if index < len(FIXTURES) - 1:
            sample_seconds += elapsed
    return Qualification(TIMED_POSITIONS, sample_seconds)


def _read_cache(path, identity):
    try:
        with path.open("rb") as stream:
            raw = stream.read(MAX_CACHE + 1)
    except FileNotFoundError:
        return None
    try:
        if len(raw) > MAX_CACHE:
            raise ValueError
        cache = json.loads(raw)
        body = cache["body"]
        if cache["sha256"] != _digest(body) or body["schema"] != SCHEMA or body["identity"] != identity:
            raise ValueError
        if set(body) == {"schema", "identity", "refusal"}:
            refusal = body["refusal"]
            if isinstance(refusal, str) and 0 < len(refusal) <= 400 and refusal.isprintable():
                raise QualificationError(refusal)
        if set(body) == {"schema", "identity", "sample_positions", "sample_seconds"}:
            positions, seconds = body["sample_positions"], body["sample_seconds"]
            if (type(positions) is int and positions == TIMED_POSITIONS and type(seconds) in (int, float)
                    and 0 < seconds <= SUITE_TIMEOUT_SECONDS):
                return Qualification(positions, seconds)
        raise ValueError
    except (KeyError, TypeError, ValueError, RecursionError) as error:
        raise QualificationError("GPU qualification cache is damaged") from error


def qualify(directory, gpu_uuid, driver_version, image_sha256, profile_k, run, *, clock=time.monotonic):
    """Compare a fresh native run per range. run(start, length, gap, timeout) returns successful stdout bytes."""
    cuda = isinstance(gpu_uuid, str) and re.fullmatch(r"GPU-[0-9a-fA-F-]{36}", gpu_uuid)
    if not cuda and not opencl_identity(gpu_uuid):
        raise QualificationError("GPU qualification requires an exact card identity")
    if (not isinstance(driver_version, str) or not 0 < len(driver_version) <= 128
            or not driver_version.isprintable() or not driver_version.strip()):
        raise QualificationError("GPU qualification requires a known driver version")
    if not isinstance(image_sha256, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", image_sha256):
        raise QualificationError("GPU qualification requires an exact program fingerprint")
    if type(profile_k) is not int or profile_k not in (8, 16, 32, 64):
        raise QualificationError("GPU qualification requires an exact execution profile")
    if _digest((GAP_MIN, FIXTURES)) != FIXTURE_SHA256:
        raise QualificationError("GPU qualification reference fingerprint differs")

    identity = dict(gpu=gpu_uuid, driver=driver_version, image_sha256=image_sha256.lower(),
                    profile_k=profile_k, source_sha256=SOURCE_SHA256, fixture_sha256=FIXTURE_SHA256)
    folder = Path(directory) / _digest((SCHEMA, identity))
    folder.mkdir(parents=True, exist_ok=True)
    gate = SessionControllerLock(folder)
    try:
        path = folder / "result.json"
        cached = _read_cache(path, identity)
        if cached is not None:
            return cached
        body = dict(schema=SCHEMA, identity=identity)
        refusal = None
        try:
            result = _measure(run, clock)
        except InterruptedError:
            # A stopped or displaced owner did not test the card.
            raise
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
            message = " ".join(str(error).split())
            message = "".join(char for char in message if char.isprintable()) or type(error).__name__
            if not isinstance(error, QualificationError):
                message = f"GPU qualification could not run the selected program: {message}"
            refusal = QualificationError(message[:400])
            body["refusal"] = str(refusal)
        else:
            body.update(sample_positions=result.sample_positions, sample_seconds=result.sample_seconds)
        atomic_bytes(path, _encoded(dict(body=body, sha256=_digest(body))) + b"\n")
        if refusal is not None:
            raise refusal
        return result
    finally:
        gate.release()
