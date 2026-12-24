"""A2 report and deposit scripts for offline assembly and verification.

The containing output must have value zero. The caller checks that value,
ticket assignment and inclusion on the selected branch. The owner signs the
report with the request as anchor. The original signed lease travels intact.
"""

from base64 import b64encode
from dataclasses import dataclass

from autonomous_opening_proto import DEPOSIT_SIZE, _require
from autonomous_witness_proto import check_deposit
from gold_audit_proof import (ASSIGNED_CLAIM_TAG, GoldReport, MAX_GOLD_CLAIM_HEX, MAX_REPORT_BATCH,
                              MAX_SCRIPT_WORK_BYTES, MAX_SIGNATURE_BYTES)
from gold_publication import pushed_payload
from gold_ticket_plan import read_compact
from payable_gaps import MAX_PAYABLE_GAPS, decode_payable_gaps
from gold_chain_rules import reserved_seconds_until, rules_for
from horizon_gold_proof import compact, push


DEPOSIT_TAG = b"PGN-A2-DEPOSIT-1"
GAPS_DEPOSIT_TAG = b"PGN-A2-DEPOSIT-2"  # the same, followed by the payable gaps of the ticket (payable_gaps.py)
_MAX_CLAIM_BYTES = MAX_GOLD_CLAIM_HEX // 2
_MAX_PAYLOAD = len(compact(_MAX_CLAIM_BYTES)) + _MAX_CLAIM_BYTES + DEPOSIT_SIZE + 1 + 8 * MAX_PAYABLE_GAPS
# OP_RETURN, tag and at most five bytes of push framing before the payload.
_MAX_SCRIPT = 1 + len(push(DEPOSIT_TAG)) + 5 + _MAX_PAYLOAD


class _Reader:
    def __init__(self, data):
        self.data = data
        self.offset = 0

    def take(self, size):
        start = self.offset
        _require(start + size <= len(self.data), "Truncated Gold claim")
        self.offset += size
        return self.data[start:self.offset]

    def size(self):
        size, self.offset = read_compact(self.data, self.offset)
        return size

    def field(self, limit):
        size = self.size()
        _require(0 < size <= limit, "Invalid Gold claim field length")
        return self.take(size)


def _check_lease(raw):
    """ReadGoldClaimLease layout, with an optional epoch identity and ordinal."""
    lease = _Reader(raw)
    _require(any(lease.take(8)), "Empty ticket deadline")
    lease.field(MAX_SCRIPT_WORK_BYTES)
    _require(any(lease.take(16)), "Empty ticket generation")
    lease.field(MAX_SIGNATURE_BYTES)
    if lease.offset != len(raw):
        _require(len(raw) - lease.offset == 40 and any(lease.take(32)), "Invalid ticket epoch")
        lease.take(8)


def read_claim(chain, script: bytes) -> tuple[GoldReport, str, int, tuple[str, ...]]:
    """Decode a canonical assigned claim at any batch position, without authenticating it."""
    _require(type(script) is bytes and 0 < len(script) <= _MAX_CLAIM_BYTES, "Invalid Gold claim size")
    claim = _Reader(pushed_payload(script, ASSIGNED_CLAIM_TAG))
    request = claim.take(32)[::-1].hex()
    number = int.from_bytes(claim.take(8), "little")
    round_index = int.from_bytes(claim.take(4), "little")
    owner = claim.field(MAX_SCRIPT_WORK_BYTES).hex()
    count_root, scientific_root = claim.take(32).hex(), claim.take(32).hex()
    position = int.from_bytes(claim.take(4), "little")
    depth = claim.size()
    _require(depth <= MAX_REPORT_BATCH.bit_length() - 1, "Invalid report path length")
    path = tuple(claim.take(32).hex() for _ in range(depth))
    signature = b64encode(claim.field(MAX_SIGNATURE_BYTES)).decode("ascii")
    lease = claim.data[claim.offset:]
    _check_lease(lease)
    report = GoldReport(chain, request, number, round_index, owner, count_root, scientific_root, lease.hex())
    _require(report.claim(signature, position, path) == script.hex(), "Noncanonical Gold claim")
    return report, signature, position, path


def deposit_payload(script):
    """The pushed bytes of a deposit under either mark."""
    gaps = script.startswith(b"\x6a" + push(GAPS_DEPOSIT_TAG))
    return pushed_payload(script, GAPS_DEPOSIT_TAG if gaps else DEPOSIT_TAG)


def _carries_gaps(report):
    """Core PayableGapsCarried: the rule holds for the hour this reservation was signed at."""
    deadline = int.from_bytes(bytes.fromhex(report.assigned_ticket)[:8], "little")
    return rules_for(report.chain).payable_gaps_carried(deadline - reserved_seconds_until(report.chain, deadline))


@dataclass(frozen=True)
class Deposit:
    report: GoldReport
    signature: str
    data: bytes

    def script(self) -> bytes:
        _require(self.report.assigned_ticket is not None, "A deposit requires a ticket assignment")
        _check_lease(bytes.fromhex(self.report.assigned_ticket))
        _require(type(self.data) is bytes and len(self.data) >= DEPOSIT_SIZE, "Invalid deposit size")
        tag = GAPS_DEPOSIT_TAG if len(self.data) > DEPOSIT_SIZE else DEPOSIT_TAG
        claim = bytes.fromhex(self.report.claim(self.signature))
        _require(len(claim) <= _MAX_CLAIM_BYTES, "Oversized Gold claim")
        return b"\x6a" + push(tag) + push(compact(len(claim)) + claim + self.data)

    @classmethod
    def read(cls, chain, script: bytes, curve, verify) -> "Deposit":
        _require(type(script) is bytes and len(script) <= _MAX_SCRIPT, "Invalid deposit script size")
        payload = deposit_payload(script)
        size, start = read_compact(payload, 0)
        end = start + size
        lists = script.startswith(b"\x6a" + push(GAPS_DEPOSIT_TAG))
        gaps = payload[end + DEPOSIT_SIZE:]
        _require(len(payload) >= end + DEPOSIT_SIZE and lists == bool(gaps), "Invalid deposit framing")
        report, signature, position, path = read_claim(chain, payload[start:end])
        _require(position == 0 and not path, "A deposit must omit batch membership")
        _require(lists == _carries_gaps(report), "The payable gaps do not match the hour of the reservation")
        _require(verify(report.owner, signature, report.challenge(report.request)), "Invalid report signature")
        data = payload[end:]
        check_deposit(curve, report, data)
        return cls(report, signature, data)
