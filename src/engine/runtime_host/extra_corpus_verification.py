"""Verify extra-corpus centiles against their own A2 report on the local chain."""

from dataclasses import dataclass
from http.client import HTTPException
from pathlib import Path
import re
import sqlite3

from autonomous_deposit import Deposit
from autonomous_index import VALIDATED, validated
from autonomous_witness_proto import centile_point
from gap_witness import MAX_GAPS, centile_bounds, retained_gaps, trace
from gold_audit_proof import PARTITION_COUNT
from gold_chain_rules import rules_for
from horizon_ticket_archive import load, ticket_folder
from open_gold_audits import reports_in_block
from pgn_native_contract import opencl_identity_from_file_id
from pgn_retention_rule import minimum_gap, next_threshold_integer
from pgn_session import read_session_metadata
from self_reservations import native_ticket_id
import witness_curve


@dataclass(frozen=True)
class ReportReference:
    deposit: Deposit
    start: int
    end: int


class LocalGapsUnavailable(ValueError):
    """No readable, complete local candidate list was found in that source."""


def read_reference(rpc, report):
    """Resolve precisely the included report from the Core-validated active chain."""
    at, height = report.inclusion_block, report.inclusion_height
    identity = report.identity
    rules = rules_for(identity.genesis)
    if not at or not rules.autonomous_audits_active(height):
        return None
    try:
        if rpc.call("getblockhash", [height]) != at:
            return None
        block = rpc.call("getblock", [at, 2])
        if block["hash"] != at or block["height"] != height:
            return None
        # Core already checked script signatures and admission for this block.
        placed = reports_in_block(rules, block, identity.genesis, VALIDATED, validated,
                                  validated, lambda: ())
        exact = [entry.deposit for entry in placed if (
            entry.deposit.report.request == identity.physical_request
            and entry.deposit.report.owner == identity.owner
            and entry.deposit.report.identity[::-1].hex() == identity.a2)]
        if len(exact) != 1 or rpc.call("getblockhash", [height]) != at:
            return None
    except (HTTPException, OSError, RuntimeError, KeyError, IndexError, TypeError, ValueError):
        return None
    return ReportReference(exact[0], report.start, report.end)


_MAXIMUM_MERIT_21_THRESHOLD = minimum_gap((1 << 128) - 1, "21")


def meets_corpus_merit(prime, gap):
    """Use the production pointwise transition, shared by every gap of this size."""
    if (type(prime) is not int or type(gap) is not int
            or not 1 < prime < 1 << 128 or not prime & 1 or not 0 < gap < 1 << 63 or gap % 2):
        return False
    return gap >= _MAXIMUM_MERIT_21_THRESHOLD or prime < next_threshold_integer(gap, "21")


def centile_fingerprints(reference, index, gaps, *, curve=witness_curve):
    """Return the committed and independently calculated point encodings, in hex."""
    if reference is None:
        return None, None
    deposit = reference.deposit
    expected = None
    try:
        lower, upper = centile_bounds(reference.start, reference.end, index)
        expected = deposit.data[index * 32:(index + 1) * 32].hex()
        if not isinstance(gaps, (tuple, list)) or len(gaps) > MAX_GAPS:
            return expected, None
        if any(not meets_corpus_merit(prime, gap) for prime, gap in gaps):
            return expected, None
        sample = trace(lower, upper, gaps)
    except (TypeError, ValueError, OverflowError):
        return expected, None
    return expected, centile_point(curve, deposit.report, index, sample).hex()


def verify_centile(reference, index, gaps, *, curve=witness_curve):
    """True for the exact authorized list, False for a mismatch, None for no reference."""
    expected, actual = centile_fingerprints(reference, index, gaps, curve=curve)
    if reference is None:
        return None
    return actual is not None and actual == expected


def _plain_directory(path):
    return path.is_dir() and not path.is_symlink() and not getattr(path.lstat(), "st_file_attributes", 0) & 0x400


def _named_children(parent, matches):
    try:
        if _plain_directory(parent):
            for child in parent.iterdir():
                if matches(child.name) and _plain_directory(child):
                    yield child
    except OSError:
        return


def local_ticket_roots(state_roots):
    """Discover the configured native workspace layouts once per scan."""
    candidates = {}
    light_worker = re.compile(r"worker-(?:[1-9]|[1-5][0-9]|6[0-3])").fullmatch
    binding = re.compile(r"[0-9a-f]{64}").fullmatch
    cuda_directory = re.compile(r"GPU-[0-9a-fA-F-]{36}").fullmatch
    for path in state_roots:
        root = Path(path)
        try:
            if not _plain_directory(root):
                continue
        except OSError:
            continue
        candidates[root] = None
        for child in _named_children(root, light_worker):
            candidates[child] = None
        for child in _named_children(root / "cpu", binding):
            candidates[child] = None
        for gpu in _named_children(root / "gpu", lambda name: cuda_directory(name) or opencl_identity_from_file_id(name)):
            for child in _named_children(gpu, binding):
                candidates[child] = None
    return tuple(candidates)


def find_local_ticket_folders(report, state_roots):
    """Find the native ticket workspace for this request. A2 verifies each generation."""
    ticket = native_ticket_id(report.identity.physical_request)
    for root in state_roots:
        folder = Path(root) / "tickets" / ticket
        try:
            if not all(_plain_directory(path) for path in (folder.parent.parent, folder.parent, folder)):
                continue
            archived = load(ticket_folder(folder))
            if archived is None:
                metadata = read_session_metadata(folder)
                if metadata.get("state") != "COMPLETE" or metadata.get("current_chunk"):
                    continue
                configuration = metadata["configuration"]
            else:
                configuration = archived["configuration"]
            if (configuration["ticket_id"] == ticket
                    and int(configuration["start"]) == report.start
                    and int(configuration["end"]) == report.end):
                yield folder
        except (OSError, sqlite3.Error, KeyError, TypeError, ValueError):
            continue


def local_centiles(folder, start, end):
    """Yield the complete local retained list, in 100 units and without changing the source."""
    try:
        rows = retained_gaps(folder)
    except (OSError, sqlite3.Error, EOFError, KeyError, TypeError, ValueError) as error:
        raise LocalGapsUnavailable("Local retained gaps cannot be read") from error
    previous = start - 1
    for prime, gap in rows:
        if not previous < prime < end or not 0 < gap < 1 << 63:
            raise LocalGapsUnavailable("Local retained gaps leave their ordered ticket interval")
        previous = prime
    position = 0
    for index in range(PARTITION_COUNT):
        _, upper = centile_bounds(start, end, index)
        begin = position
        while position < len(rows) and rows[position][0] < upper:
            position += 1
        gaps = tuple(rows[begin:position])
        # Legacy retention can include pairs below merit 21. Removing them changes
        # the authenticated list, and keeping them would exceed the corpus scope.
        yield None if any(not meets_corpus_merit(*pair) for pair in gaps) else gaps
