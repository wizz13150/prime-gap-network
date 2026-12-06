"""Convert a verified Light Miner assignment into stock engine input."""

from pgn_native_contract import encode_target_q16, fields
from report_commitment import decimal, hash_text


def prepare_native_ticket(assignment):
    ticket = hash_text(assignment["ticket"])
    start, end = decimal(assignment["start"]), decimal(assignment["end"])
    if assignment["state"] != "assigned" or ticket == "0" * 64 or start >= end:
        raise ValueError("An active native ticket with a non-empty range is required")
    centiles = assignment.get("gold_audit_centiles", 5)
    if type(centiles) is not int or centiles not in (4, 5):
        raise ValueError("Unknown native ticket centile profile")
    retention = "POINTWISE_RETAINED_MERIT_21" if centiles == 4 else "POINTWISE_RETAINED_MERIT_20_5"
    return {
        "schema": "PGN_HORIZON_ENGINE_TICKET_V1",
        "ticket_id": ticket,
        "start": str(start),
        "end": str(end),
        "target_merit_q16": encode_target_q16(assignment),
        "gold_target": {"numerator": str(assignment["target_numerator"]),
                        "denominator": str(assignment["target_denominator"])},
        "threshold_policy": fields(start, end, retention_policy=retention)["threshold_policy"],
    }
