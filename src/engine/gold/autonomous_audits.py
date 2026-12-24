"""Offline engine for PGN-A2-DEPOSIT-1 and PGN-A2-RECEIPT-1.

Inputs from the node (height, block, claim, batch root, draw and assignment
admission) must all describe the same branch. Nothing here opens a connection.
The only operation with access to the report owner's signer is prepare_report.
"""
from base64 import b64encode
from dataclasses import dataclass, replace

import autonomous_witness_proto as witness
from autonomous_deposit import Deposit, _Reader, read_claim
from autonomous_opening_proto import _PublicTree, _require, compute_centile
from gold_audit_proof import (GoldReport, MAX_GOLD_CLAIM_HEX, MAX_SCRIPT_WORK_BYTES, MAX_SIGNATURE_BYTES,
                              PARTITION_COUNT, ReportBatch, _actor, _digest, _field, _signature)
from gold_chain_rules import open_audit_seed
from horizon_gold_proof import compact
from open_gold_audits import ticket_subject
from self_reservations import SelfReservation
from ticket_intent import _id, scoped_audit_challenge


RECEIPT_TAG = b"PGN-A2-RECEIPT-1"


def reservation(report, verify):
    """Authenticate the original signed hour, even when the audit is much later."""
    _require(report.round_index == 0 and report.assigned_ticket is not None, "Invalid self reservation")
    raw = _Reader(bytes.fromhex(report.assigned_ticket))
    deadline = int.from_bytes(raw.take(8), "little")
    issuer = raw.field(MAX_SCRIPT_WORK_BYTES).hex()
    generation = raw.take(16).hex()
    signature = b64encode(raw.field(MAX_SIGNATURE_BYTES)).decode("ascii")
    lease = SelfReservation(report.chain, issuer, report.range_number, report.request,
                            deadline, generation, signature)
    _require(issuer == report.owner and lease.lease_wire() == report.assigned_ticket and
             verify(issuer, signature, lease.challenge()), "Invalid self reservation")
    return lease


@dataclass(frozen=True)
class SubmittedReport:
    """One delivery. The optional parent signature is for a winning claim."""
    script: bytes
    winner_signature: str | None


def prepare_report(curve, rules, height, lease, round_index, scientific_root, samples, sign, *, parent=None,
                   gaps=b""):
    """Commit exactly 100 ordered (count, trace) samples from the completed ticket."""
    _require(rules.autonomous_audits_active(height), "Report predates autonomous audits")
    _require(round_index == 0, "Self reservation requires round zero")
    root, points = witness.deposit(curve, lease.genesis, lease.request, samples, gaps,
                                   lease.owner if gaps else None)
    report = GoldReport(lease.genesis, lease.request, lease.range, round_index, lease.owner,
                        root, scientific_root, lease.lease_wire())
    deposit = Deposit(report, sign(report.owner, report.challenge(report.request)), points)
    winner = None if parent is None else sign(report.owner, report.challenge(parent))
    return SubmittedReport(deposit.script(), winner)


@dataclass(frozen=True)
class Placed:
    deposit: Deposit
    height: int
    block: str
    position: int
    path: tuple[str, ...]

    @property
    def subject(self):
        r = self.deposit.report
        return ticket_subject(r.request, r.owner) if self.path else r.request

    @property
    def member(self):
        r = self.deposit.report
        return (dict(block=self.block, request_id=r.request, report_id=r.identity[::-1].hex(),
                     owner=r.owner) if self.path else None)

    @property
    def claim(self):
        return bytes.fromhex(self.deposit.report.claim(self.deposit.signature, self.position, self.path))


def _read(curve, chain, script, verify, admits):
    item = Deposit.read(chain, script, curve, verify)
    lease = reservation(item.report, verify)
    _require(admits(item.report, lease), "Ticket not admitted at inclusion")
    return item


def template_reports(curve, rules, height, chain, parent, submissions, verify, admits):
    """A peer can assemble the Gold and its complete sorted batch after the owners stop."""
    _require(rules.autonomous_audits_active(height), "Unexpected autonomous batch")
    rows = [(_read(curve, chain, row.script, verify, admits), row) for row in submissions]
    batch = ReportBatch((d.report for d, _ in rows), owned=True)
    winners = [(d.report, row.winner_signature) for d, row in rows if row.winner_signature is not None]
    _require(len(winners) == 1, "Expected one winning report")
    winner, signature = winners[0]
    _require(verify(winner.owner, signature, winner.challenge(parent)), "Wrong Gold parent")
    scripts = tuple(row.script for _, row in sorted(rows, key=lambda pair: _id(pair[0].report.request)))
    for item, _ in rows:
        r = item.report
        _require(r.request == winner.request or
                 len(r.claim(item.signature, *batch.path_for(r.request))) <= MAX_GOLD_CLAIM_HEX,
                 "Report with placement exceeds claim budget")
    claim = winner.claim(signature, *batch.path_for(winner.request))
    _require(len(claim) <= MAX_GOLD_CLAIM_HEX, "Winning report exceeds claim budget")
    return claim, batch.root, scripts


def read_inclusion(curve, rules, height, chain, block, parent, claim, root, outputs, verify, admits):
    """Reconstruct ALL jobs from the block. outputs contains only (amount, deposit script) pairs.

    The branch admission callback checks ticket plan, range and prior inclusions.
    Neither the sender's batch database nor the owner's local state is needed.
    """
    _require(rules.autonomous_audits_active(height), "Unexpected autonomous inclusion")
    _id(block)
    winner, signature, pos, path = read_claim(chain, bytes.fromhex(claim))
    _require(verify(winner.owner, signature, winner.challenge(parent)), "Wrong Gold parent")
    items = []
    for amount, script in outputs:
        _require(type(amount) is int and amount == 0, "A deposit must not transfer funds")
        item = _read(curve, chain, script, verify, admits)
        _require(not items or _id(items[-1].report.request) < _id(item.report.request),
                 "Unordered or repeated deposit")
        items.append(item)
    batch = ReportBatch((d.report for d in items), owned=True)
    _require(batch.root == root and pos < len(items) and items[pos].report == winner
             and batch.path_for(winner.request) == (pos, list(path)), "Incomplete or different batch")
    # The winning report is authenticated by the claim itself. Every other
    # report supplies its place, including the first member at position zero.
    return tuple(Placed(item, height, block, 0, ()) if index == pos else
                 Placed(item, height, block, index, tuple(batch.path_for(item.report.request)[1]))
                 for index, item in enumerate(items))


@dataclass(frozen=True)
class AuditJob:
    placed: Placed
    draw: witness.Round
    start: int
    end: int
    prior: bool = False  # drawn before the report was in a block (getpgngoldpriordraw)

    @classmethod
    def from_prior_draw(cls, rules, placed, tip_height, draw):
        """A finished report not in a block yet, drawn on the tip (Alex, 16 Dec 2026: the audits are available
        as soon as the line is orange). The answers do not depend on the report's place: once a block holds
        the report, the receipt is made with placed() and this same draw."""
        r = placed.deposit.report
        _require(type(tip_height) is int and rules.prior_anchor_open(tip_height + 1) and
                 draw.get("prior") is True and draw.get("autonomous") is True and draw.get("audited") is False and
                 draw.get("owner") == r.owner and draw.get("request_id") == r.request and
                 draw.get("report_id") == r.identity[::-1].hex(), "No finished report at this tip")
        beacon = draw.get("beacon")
        _require(draw.get("window") == rules.draw.window(0) and
                 draw.get("seed") == open_audit_seed(r.chain, beacon, r.request, draw["report_id"]),
                 "Inconsistent prior draw")
        scope = "0020" + _digest(b"PGN/A2/DRAW/1", r.owned_leaf, _id(beacon)).hex()
        universal = rules.universal_auditors_active(tip_height + 1)
        round_ = witness.Round(r, beacon, scope, tuple(draw["ranked"]), 0, draw["bootstrap"], draw["solo"], universal)
        start, end = int(draw["start"]), int(draw["end"])
        _require(0 <= start and end - start >= PARTITION_COUNT, "Invalid ticket bounds")
        return cls(placed, round_, start, end, True)

    def placed_in(self, placed):
        """This prior audit once its report is in a block: same draw, the report's real place."""
        _require(self.prior and placed.deposit == self.placed.deposit, "Different report")
        return replace(self, placed=placed)

    @classmethod
    def from_draw(cls, rules, placed, tip_height, draw):
        """Use the local getpgngoldauditdraw result for the claim, never a sender's range."""
        if draw.get("prior") is True:
            return cls.from_prior_draw(rules, placed, tip_height, draw)
        r = placed.deposit.report
        _require(rules.autonomous_audits_active(placed.height) and type(tip_height) is int and
                 tip_height >= rules.audit_anchor_height(placed.height) and draw.get("autonomous") is True and
                 draw.get("claim_block") == placed.block and
                 draw.get("audited") is False and draw.get("owner") == r.owner and
                 draw.get("request_id") == r.request and draw.get("report_id") == r.identity[::-1].hex(),
                 "No pending report on this branch")
        after = tip_height - rules.audit_anchor_height(placed.height)
        beacon = draw.get("beacon")
        _require(draw.get("window") == rules.draw.window(after) and
                 draw.get("seed") == open_audit_seed(r.chain, beacon, r.request, draw["report_id"]),
                 "Inconsistent beacon or draw")
        # A common non-signing scope in the existing challenger field. No
        # server identity, enrollment, extra payout or secret is involved.
        scope = "0020" + _digest(b"PGN/A2/DRAW/1", r.owned_leaf, _id(beacon)).hex()
        universal = rules.universal_auditors_active(tip_height + 1)
        _require(draw.get("universal", False) is universal, "Core and engine disagree on audit eligibility")
        round_ = witness.Round(r, beacon, scope, tuple(draw["ranked"]), after,
                               draw["bootstrap"], draw["solo"], universal)
        start, end = int(draw["start"]), int(draw["end"])
        _require(0 <= start and end - start >= PARTITION_COUNT, "Invalid ticket bounds")
        return cls(placed, round_, start, end)

    def _message(self, actor, digest):
        return scoped_audit_challenge(self.draw.report.chain, digest[::-1].hex(), self.draw.beacon, actor)

    def _verifier(self, verify):
        return lambda actor, sig, digest: verify(actor, b64encode(sig).decode("ascii"), self._message(actor, digest))

    def answer(self, curve, actor, slot, sign, *, compute=compute_centile):
        """Each auditor recomputes its four centiles from the public interval."""
        self.draw.scope(actor, slot)
        samples = (compute(self.start, self.end, index) for index in self.draw.partitions[slot])
        return witness.answer(curve, self.draw, actor, slot, samples,
                              lambda digest: _signature(sign(actor, self._message(actor, digest))))

    def committed(self, slot):
        """The four points the miner deposited for this slot."""
        data = self.placed.deposit.data
        return b"".join(data[32 * i:32 * (i + 1)] for i in self.draw.partitions[slot])

    def verify_dispute(self, curve, item, points, verify):
        """An auditor who finds another witness proves it on its own points. No receipt can hold them."""
        _require(type(points) is bytes and len(points) == 4 * 32 and points != self.committed(item.slot),
                 "This answer disputes nothing")
        keys = [None, None]
        keys[item.slot] = [points[32 * i:32 * (i + 1)] for i in range(4)]
        witness._check_answer(curve, self.draw, item, keys, self._verifier(verify))

    def _prefix(self, frontier):
        return (RECEIPT_TAG + _field(self.placed.claim) + _id(self.draw.beacon) + _actor(self.draw.challenger)
                + compact(len(frontier)) + b"".join(bytes.fromhex(node) for node in frontier))

    def verify_answer(self, curve, item, verify):
        """Authenticate one slot before it affects the next ticket's priority."""
        frontier = _PublicTree(self.draw.report, self.placed.deposit.data).open_sample(self.draw.partitions)
        keys = witness.verify_count_opening(self.draw.report.count_root, self.draw.partitions, frontier)
        witness._check_answer(curve, self.draw, item, keys, self._verifier(verify))

    def assemble(self, curve, answers, verify):
        receipt = witness.assemble(curve, self.draw, self.placed.deposit.data, answers, self._verifier(verify))
        return self._prefix(receipt.frontier) + b"".join(
            _actor(a.actor) + a.proofs + _field(a.signature) for a in receipt.answers)

    def verify(self, curve, wire, verify):
        """The branch independently determines every field before the two answers."""
        frontier = _PublicTree(self.draw.report, self.placed.deposit.data).open_sample(self.draw.partitions)
        prefix = self._prefix(frontier)
        _require(type(wire) is bytes and wire.startswith(prefix), "Receipt does not match the report or beacon")
        reader = _Reader(wire)
        reader.offset = len(prefix)
        answers = tuple(witness.Answer(reader.field(MAX_SCRIPT_WORK_BYTES).hex(), slot,
                                       reader.take(4 * 64), reader.field(MAX_SIGNATURE_BYTES))
                        for slot in range(2))
        _require(reader.offset == len(wire), "Trailing receipt bytes")
        return witness.verify_receipt(curve, self.draw, witness.Receipt(answers, frontier), self._verifier(verify))
