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
# A card that needs the whole two hours of a ticket takes 290 seconds for the reference ranges.
SUITE_TIMEOUT_SECONDS = 330
SOURCE_SHA256 = "beeb0a7949cfc30af299c359e609e7ac972543c61cd073d0f545df7c3380a500"
FIXTURE_SHA256 = "56b0f1dd1da6d5f83023558e7b1a524f7957939f775fbd6732faa31731546ced"
GAP_MIN = 976
# The longest range covers 154 full K64 descriptors and a half descriptor.
# Each reference row has both endpoints within its range.
FIXTURES = (
    (148782895792664862720, 9_953_586_708_480, (
        (148782896190849894551, 978),
        (148782896207757355289, 1002),
        (148782896240049347039, 1002),
        (148782896823419002693, 1008),
        (148782896919039747037, 1002),
        (148782897558748661809, 1018),
        (148782897617720771491, 1030),
        (148782897696845757313, 988),
        (148782897882288442691, 1080),
        (148782897965539123537, 1054),
        (148782898110023746951, 1042),
        (148782898123126643891, 1040),
        (148782898269301564921, 1012),
        (148782898446236874433, 1008),
        (148782898493480871671, 1026),
        (148782899209792636717, 1006),
        (148782900544286738083, 994),
        (148782900965042296801, 1012),
        (148782901151059524599, 1040),
        (148782901416548106821, 980),
        (148782901954444167989, 992),
        (148782901964905605251, 1002),
        (148782902023400075993, 980),
        (148782902637819372037, 1036),
        (148782902673280706143, 978),
        (148782903220620931121, 1052),
        (148782903452851648271, 986),
        (148782903638268835483, 976),
        (148782903959843823013, 996),
        (148782904152651198919, 1020),
        (148782904265172396029, 1050),
        (148782904657435889353, 996),
        (148782904987790897099, 1008),
        (148782905012870533519, 984),
        (148782905193387881749, 994),
        (148782905705101538081, 992),
    )),
    (148782952999999999980, 64_424_509_440, ()),
    (148782779121115313000, 8_192, ((148782779121115316491, 976),)),
)
TIMED_START, TIMED_LENGTH, _ = max(FIXTURES, key=lambda fixture: fixture[1])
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
    rb"\[pgn-counters\] time_ns=(\d{1,20}) positions=(\d{1,20}) gaps=(\d{1,20}) tests=(\d{1,20}) "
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


def _check_output(output, start, length, expected, profile_k):
    if type(output) is not bytes or len(output) > MAX_OUTPUT:
        raise QualificationError("Native GPU output is invalid or exceeds its byte budget")
    rows = []
    positions = tests = batches = previous_ns = 0
    first_ns = first_positions = 0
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
            measured_ns, covered, gaps, count, pages, processed, emitted = map(int, match.groups())
            if not (positions < covered <= length and count >= tests and pages == batches + 1
                    and covered == min(length, pages * _descriptor_span(profile_k) - start % 30)
                    and measured_ns >= previous_ns and gaps == processed == emitted == len(rows)):
                raise QualificationError("Native GPU progress counters disagree with the reported work")
            if not batches:
                first_ns, first_positions = measured_ns, covered
            positions, tests, batches = covered, count, pages
            previous_ns = measured_ns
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
    return first_positions, (previous_ns - first_ns) / 1e9


def _measure(run, clock, profile_k):
    deadline = clock() + SUITE_TIMEOUT_SECONDS
    sample = None
    for start, length, expected in FIXTURES:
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
            first_positions, seconds = _check_output(output, start, length, expected, profile_k)
            if length == TIMED_LENGTH:
                positions = length - first_positions
                if positions != _timed_positions(profile_k) or not 0 < seconds <= elapsed:
                    raise QualificationError("GPU timed range lacks valid descriptor timing")
                sample = Qualification(positions, seconds)
        except (TimeoutError, subprocess.TimeoutExpired) as error:
            raise QualificationError(f"GPU qualification exceeded {SUITE_TIMEOUT_SECONDS} seconds") from error
        except QualificationError as error:
            raise QualificationError(f"GPU qualification at {start}: {error}") from error
    return sample


def _timed_positions(profile_k):
    return TIMED_LENGTH - _descriptor_span(profile_k) + TIMED_START % 30


def _descriptor_span(profile_k):
    return profile_k * (30 << 25)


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
        if set(body) == {"schema", "identity", "sample_positions", "sample_seconds"}:
            positions, seconds = body["sample_positions"], body["sample_seconds"]
            if (type(positions) is int and positions == _timed_positions(identity["profile_k"])
                    and type(seconds) in (int, float)
                    and 0 < seconds <= SUITE_TIMEOUT_SECONDS):
                return Qualification(positions, seconds)
    except (KeyError, TypeError, ValueError, RecursionError):
        pass
    return None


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
        try:
            result = _measure(run, clock, profile_k)
        except InterruptedError:
            # A stopped or displaced owner did not test the card.
            raise
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
            message = " ".join(str(error).split())
            message = "".join(char for char in message if char.isprintable()) or type(error).__name__
            if not isinstance(error, QualificationError):
                message = f"GPU qualification could not run the selected program: {message}"
            raise QualificationError(message[:400]) from error
        body = dict(schema=SCHEMA, identity=identity, sample_positions=result.sample_positions,
                    sample_seconds=result.sample_seconds)
        atomic_bytes(path, _encoded(dict(body=body, sha256=_digest(body))) + b"\n")
        return result
    finally:
        gate.release()
