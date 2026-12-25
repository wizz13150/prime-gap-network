"""The gaps a report asks the chain to pay, carried by the report itself (Core payable_gaps.h, Alex 24 Dec 2026).

Every node finds each of them again alone: the miner has nothing to send once its report has left, and nothing to claim.
The list follows the 100 points of the deposit and takes the first unused leaf of their tree, so the owner signs it and
the auditors open it with the rest. Nothing here decides a payment: Core does, a true gap too small is just not paid.
"""
from gold_audit_proof import _digest
from gold_chain_rules import reserved_seconds_until, rules_for
from pgn_retention_rule import minimum_gap_ratio

MAX_PAYABLE_GAPS = 100  # Core MaximumPayableGaps: as many as the engine keeps in its list of best gaps
_ROW = 9  # offset of the lower prime on seven bytes, half of the gap on two, little endian


def encode_payable_gaps(start, end, gaps):
    """The list of (lower prime, gap), by growing lower prime. Always at least its count, even without any gap."""
    gaps = sorted(gaps)
    if len(gaps) > MAX_PAYABLE_GAPS or len({lower for lower, _ in gaps}) != len(gaps):
        raise ValueError("Expected a bounded list of distinct gaps")
    if any(not start <= lower < end or gap % 2 or not 0 < gap < 1 << 17 for lower, gap in gaps):
        raise ValueError("A gap lies outside its ticket")
    return bytes([len(gaps)]) + b"".join((lower - start).to_bytes(7, "little") + (gap // 2).to_bytes(2, "little")
                                         for lower, gap in gaps)


def decode_payable_gaps(wire):
    """((offset, gap), ...) of a list in its only encoding."""
    if not wire or wire[0] > MAX_PAYABLE_GAPS or len(wire) != 1 + wire[0] * _ROW:
        raise ValueError("Malformed payable gaps of a deposit")
    gaps = tuple((int.from_bytes(wire[i:i + 7], "little"), 2 * int.from_bytes(wire[i + 7:i + 9], "little"))
                 for i in range(1, len(wire), _ROW))
    if any(not gap for _, gap in gaps) or any(a[0] >= b[0] for a, b in zip(gaps, gaps[1:])):
        raise ValueError("Malformed payable gaps of a deposit")
    return gaps


def carries_gaps(report):
    """Core PayableGapsCarried: the rule holds for the hour this reservation was signed at."""
    if report.assigned_ticket is None:
        return False
    deadline = int.from_bytes(bytes.fromhex(report.assigned_ticket)[:8], "little")
    return rules_for(report.chain).payable_gaps_carried(deadline - reserved_seconds_until(report.chain, deadline))


def payable_gaps_leaf(wire):
    decode_payable_gaps(wire)
    return _digest(b"PGN/GOLD/PAYABLE-GAPS/1", wire)


def report_payable_gaps(computed, lowest):
    """The list of one sealed report: every gap that any target may pay, down to three merits under the lowest target
    (numerator, denominator). A target that moved, or a branch that changed, then never leaves one out."""
    numerator, denominator = lowest
    start, end = int(computed["start"]), int(computed["end"])
    rows = {(int(row["lower_prime"]), int(row["gap"])) for row in computed["best"]}
    # A list Core would refuse never costs the ticket: the largest gaps first, at most a full list.
    kept = sorted((row for row in rows if start <= row[0] < end and
                   row[1] >= minimum_gap_ratio(row[0], numerator - 3 * denominator, denominator)), key=lambda row: -row[1])
    return encode_payable_gaps(start, end, kept[:MAX_PAYABLE_GAPS])
