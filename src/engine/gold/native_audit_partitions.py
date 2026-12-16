"""Translate verified LightWorkClient audit assignments into stock native tickets."""

from hashlib import sha256

from horizon_network_audits import partition_ticket
from pgn_native_contract import encode_target_q16
from pgn_threshold_pointwise import MERIT_21_POLICY_ID, POLICY_ID
from report_commitment import decimal, hash_text, validate_computed_report


def prepare_native_audit(assignment, *, centiles=5):
    """Return sorted consensus indices and matching engine tickets without starting work."""
    try:
        request = hash_text(assignment["request_id"])
        slot, attempt = assignment["slot"], assignment["attempt"]
        parts = assignment["ranges"]
        target = encode_target_q16(assignment)
    except (TypeError, KeyError) as exc:
        raise ValueError("Incomplete audit assignment") from exc
    if (request == "0" * 64 or type(slot) is not int or slot not in (0, 1)
            or type(attempt) is not int or not 0 <= attempt < 1 << 32
            or centiles not in (4, 5) or type(parts) is not list or len(parts) != centiles):
        raise ValueError("Audit partition count differs from the active profile")

    indices = []
    previous_end = 0
    for part in parts:
        if type(part) is not dict or part.keys() != {"index", "start", "end"}:
            raise ValueError("Malformed audit partition")
        index = part["index"]
        start, end = decimal(part["start"]), decimal(part["end"])
        if (type(index) is not int or not 0 <= index < 100 or (indices and index <= indices[-1])
                or start < previous_end or start >= end):
            raise ValueError("Audit partitions must be ordered, distinct and disjoint")
        indices.append(index)
        previous_end = end
    native = dict(request_id=request, slot=slot, attempt=attempt, target_merit_q16=target)
    retention = MERIT_21_POLICY_ID if centiles == 4 else POLICY_ID
    jobs = tuple(partition_ticket(native, part, retention_policy=retention) for part in parts)
    if "audit_seed" in assignment:
        seed = bytes.fromhex(hash_text(assignment["audit_seed"]))
        jobs = tuple(dict(job, ticket_id=sha256(seed + bytes.fromhex(job["ticket_id"])).hexdigest()) for job in jobs)
    return tuple(indices), jobs


def native_audit_counts(tickets, reports, *, centiles=5):
    """Validate an ordered native result set and return one uint64 count per centile."""
    if centiles not in (4, 5) or len(tickets) != centiles or len(reports) != centiles:
        raise ValueError("Audit results do not cover all partitions in the active profile")
    if len({ticket["ticket_id"] for ticket in tickets}) != len(tickets):
        raise ValueError("Repeated native partition ticket")
    totals = []
    for ticket, report in zip(tickets, reports, strict=True):
        if type(report) is not dict or report.get("state") in ("PAUSED", "YIELDED"):
            raise ValueError("Audit partition is incomplete")
        # A provisional CPU result already has counts and a valid digest.
        # It is retained for scientific finalization, never for a signature.
        if report.get("scientific_finalization_pending", False) is not False:
            raise ValueError("Audit partition requires scientific finalization")
        start, end = ticket["start"], ticket["end"]
        expected = dict(ticket=ticket["ticket_id"], start=start, length=str(int(end) - int(start)))
        try:
            body = validate_computed_report(report, expected)
        except (KeyError, TypeError) as exc:
            raise ValueError("Malformed native partition report") from exc
        if body["policy_sha256"] != ticket["threshold_policy"]["sha256"]:
            raise ValueError("Native partition policy does not match the prepared ticket")
        totals.append(decimal(str(sum(int(count) for count in body["counts"])), (1 << 64) - 1))
    return tuple(totals)
