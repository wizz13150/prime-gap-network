"""Issuer-free Gold audits, opened on the beacon after the claim.

On a genesis whose rules say DRAWN_RECENT_WORK (gold_chain_rules.py) nobody is enrolled
to challenge or to audit. A claimed Gold is audited in three steps, each by any node:

1. Opening, by the miner, once the beacon (the block right after its claim block) is
   accepted. The receipt format still names a challenger with a signed pledge, but on
   these chains the challenger chooses nothing: the samples come from the beacon
   (Core GoldAuditSampleSeed). Any script but the miner's may open, so the miner opens
   with a separate local key and never waits for a stranger. It signs the report
   acknowledgement and opens its count commitment at the eight sampled centiles.
2. Answers, by drawn auditors. A node answers only when its own Core says it is drawn
   (getpgngoldauditdraw; in the bootstrap every non-miner may answer). It recomputes
   the counts of the sampled centiles with its own engine, never reads them from the
   miner, and signs one answer per slot. Answering both slots lets the miner complete
   the receipt with any two distinct auditors.
3. Receipt: Core (pgnpreviewearlyaudit) verifies the whole receipt against the chain,
   then any Gold block carries it (the early_gold_audits witness).

Issuer chains never reach this module: their audits keep early_gold_challenges.py.
"""

from dataclasses import dataclass
from hashlib import sha256
from secrets import token_bytes

from gold_audit_proof import EarlyAuditScope, EarlyGoldAudit, GoldReport, MAX_EARLY_GOLD_RECEIPTS_PER_BLOCK
from gold_chain_rules import open_audit_seed, rules_for
from horizon_gold_proof import compact
from ticket_intent import _id

SLOTS = 2
BATCH_TAG = b"PGN-EARLY-BATCH-1"


class OpenGoldAuditError(ValueError):
    pass


def _require(condition, what):
    if not condition:
        raise OpenGoldAuditError(what)


def _open_chain(chain):
    _require(rules_for(chain).open_audits, "This chain enrolls its challengers and auditors")


@dataclass(frozen=True)
class OpenGoldAuditOpening:
    """What the miner publishes once the beacon exists: enough for any node to answer and to check."""

    report: GoldReport
    beacon: str
    challenger: str
    nonce: str
    pledge: str
    acknowledgement: str
    opening: str
    # A ticket without a Gold (chains that audit every report): (block, position, path) of the report in the
    # report batch that block carries. None for the Gold claimed in the block before the beacon.
    place: tuple | None = None

    def __post_init__(self):
        _open_chain(self.report.chain)
        _require(self.report.assigned_ticket is not None, "An issuer-free Gold carries its own reservation")
        _require(self.challenger != self.report.owner, "The miner cannot open its own audit")
        for value in (self.beacon, self.nonce):
            _id(value)
        _require(type(self.opening) is str and len(self.opening) == 322 and self.opening.startswith("4b"),
                 "Expected the compact count opening of eight centiles")
        bytes.fromhex(self.opening)
        if self.place is not None:
            _require(type(self.place) is tuple and len(self.place) == 3, "Expected a report's place in its batch")
            block, position, path = self.place
            _id(block)
            _require(type(path) is tuple and 0 < len(path) <= 16 and type(position) is int
                     and 0 <= position < 1 << len(path), "Expected a report's place in its batch")
            for node in path:
                _require(type(node) is str and len(node) == 64, "Expected a report's place in its batch")
                bytes.fromhex(node)

    @property
    def subject(self):
        """What this audit settles: the Gold's request, or ticket_subject of a ticket without a Gold (a rival's
        ticket or a Gold may share its request; Core records it under its own fact, once per request and owner)."""
        return self.report.request if self.place is None else ticket_subject(self.report.request, self.report.owner)

    @property
    def member(self):
        """The report param of getpgngoldauditdraw for a ticket without a Gold, else None."""
        if self.place is None:
            return None
        return dict(block=self.place[0], request_id=self.report.request, report_id=self.report_id,
                    owner=self.report.owner)

    @property
    def scope(self):
        return EarlyAuditScope(self.report.chain, self.beacon, self.report.request, self.report.owner, self.challenger)

    @property
    def seal(self):
        return self.scope.digest("SEAL", self.nonce)

    @property
    def report_id(self):
        return self.report.identity[::-1].hex()

    @property
    def seed(self):
        return open_audit_seed(self.report.chain, self.beacon, self.report.request, self.report_id)

    @property
    def audit(self):
        return EarlyGoldAudit(self.report, self.scope, self.seed)

    @property
    def partitions(self):
        return self.audit.partitions

    @property
    def claim(self):
        """The report as the receipt names it: the acknowledgement takes the place of the claim signature."""
        if self.place is None:
            return self.report.claim(self.acknowledgement)
        return self.report.claim(self.acknowledgement, self.place[1], self.place[2])

    def verify(self, verify):
        """Both signatures bind this miner and this challenger to this report at this beacon."""
        scope, seal = self.scope, self.seal
        return (verify(self.challenger, self.pledge, scope.pledge(seal))
                and verify(self.report.owner, self.acknowledgement, scope.acknowledgement(seal, self.report_id)))

    def sampled_counts(self):
        """The miner's counts at the sampled centiles, as committed (for its own checks only)."""
        raw = bytes.fromhex(self.opening)[97:]
        return tuple(int.from_bytes(raw[8 * i:8 * i + 8], "little") for i in range(8))

    def to_wire(self):
        r = self.report
        return dict(chain=r.chain, request=r.request, range=r.range_number, round=r.round_index, owner=r.owner,
                    count_root=r.count_root, scientific_root=r.scientific_root, ticket=r.assigned_ticket,
                    beacon=self.beacon, challenger=self.challenger, nonce=self.nonce, pledge=self.pledge,
                    acknowledgement=self.acknowledgement, opening=self.opening,
                    **({} if self.place is None else {"place": place_wire(self.place)}))

    @classmethod
    def from_wire(cls, wire):
        _require(type(wire) is dict, "Malformed open audit opening")
        try:
            report = GoldReport(wire["chain"], wire["request"], wire["range"], wire["round"], wire["owner"],
                                wire["count_root"], wire["scientific_root"], wire["ticket"])
            return cls(report, wire["beacon"], wire["challenger"], wire["nonce"], wire["pledge"],
                       wire["acknowledgement"], wire["opening"], place_from_wire(wire.get("place")))
        except (KeyError, TypeError) as error:
            raise OpenGoldAuditError("Malformed open audit opening") from error


def ticket_subject(request, owner):
    """The engine's key of a ticket without a Gold: one per request and owner, as Core's TicketAuditSubject (a new
    blind changes the report's roots and leaf, never this). Local to the engine: Core computes its own."""
    return sha256(b"PGN/GOLD/TICKET-AUDIT/1\0" + bytes.fromhex(request) + sha256(bytes.fromhex(owner)).digest()).hexdigest()


def member_subject(member):
    """OpenGoldAuditOpening.subject of a ticket without a Gold, from the draw's report param."""
    _require(type(member) is dict and member.keys() == {"block", "request_id", "report_id", "owner"}
             and all(type(value) is str for value in member.values()), "Malformed report of a batch")
    identity = bytes.fromhex(member["report_id"])[::-1]
    _require(len(identity) == 32 and _id(member["block"]) and _id(member["request_id"]),
             "Malformed report of a batch")
    return ticket_subject(member["request_id"], member["owner"])


def place_wire(place):
    return dict(block=place[0], position=place[1], path=list(place[2]))


def place_from_wire(wire):
    """The (block, position, path) of a report in its batch, from its wire form; None for a Gold."""
    if wire is None:
        return None
    _require(type(wire) is dict and wire.keys() == {"block", "position", "path"} and type(wire["path"]) is list,
             "Malformed report place")
    return (wire["block"], wire["position"], tuple(wire["path"]))


def open_audit(report, beacon, challenger, sign, count_proof, *, nonce=None):
    """The miner opens the audit of its claimed Gold at the beacon.

    sign(script, message) signs with the local key of script (the owner, then the challenger key);
    count_proof is the report's EarlyGoldCountProof, kept since the report was computed."""
    _open_chain(report.chain)
    _require(count_proof.count_root == report.count_root, "The count proof belongs to another report")
    nonce = token_bytes(32)[::-1].hex() if nonce is None else nonce
    draft = OpenGoldAuditOpening(report, beacon, challenger, nonce, "-", "-", "4b" + "00" * 160)
    scope, seal = draft.scope, draft.seal
    pledge = sign(challenger, scope.pledge(seal))
    acknowledgement = sign(report.owner, scope.acknowledgement(seal, draft.report_id))
    indices = tuple(index for slot in draft.partitions for index in slot)
    opening = count_proof.open(indices).hex()
    return OpenGoldAuditOpening(report, beacon, challenger, nonce, pledge, acknowledgement, opening)


def answer(opening, actor, counts_for, sign, solo=False):
    """A drawn auditor's two signed answers. counts_for(centile) recomputes one centile with this node's engine.
    solo: the Core draw says the miner may answer its own Gold (bootstrap from the solo height on)."""
    _require(solo or actor != opening.report.owner, "The miner never audits its own Gold")
    audit = opening.audit
    answers = []
    for slot in range(SLOTS):
        counts = tuple(int(counts_for(index)) for index in audit.partitions[slot])
        challenge = audit.answer_challenge(slot, actor, tuple(map(str, counts)))
        answers.append(dict(slot=slot, actor=actor, counts=list(counts), signature=sign(actor, challenge)))
    return answers


def choose_answers(opening, answers, solo=False):
    """Two answers, one per slot, from two distinct auditors, never the miner; None if not yet possible.
    solo (Core getpgngoldauditdraw "solo": a bootstrap draw from the solo height on): the miner may answer
    and one author may fill both slots, so a miner alone or two miners are audited (9 Dec 2026)."""
    owner = opening.report.owner
    by_slot = [[a for a in answers if a["slot"] == slot and (solo or a["actor"] != owner)]
               for slot in range(SLOTS)]
    pairs = [(first, second) for first in by_slot[0] for second in by_slot[1]
             if solo or first["actor"] != second["actor"]]
    if not pairs:
        return None
    # Under solo, independent auditors first: two distinct third parties, then one third party, then the miner.
    # Ties keep the order the answers arrived in (min is stable).
    first, second = min(pairs, key=lambda pair: ((pair[0]["actor"] == owner) + (pair[1]["actor"] == owner),
                                                 pair[0]["actor"] == pair[1]["actor"]))
    return [dict(actor=first["actor"], signature=first["signature"]),
            dict(actor=second["actor"], signature=second["signature"])]


def qualify(call, opening, answers, solo=False):
    """Core verifies the complete receipt on its active chain and returns its canonical bytes."""
    chosen = choose_answers(opening, answers, solo)
    _require(chosen is not None, "Two distinct auditors have not answered yet")
    result = call("pgnpreviewearlyaudit", [opening.beacon, opening.claim, opening.challenger, opening.nonce,
                                           opening.pledge, opening.opening, chosen])
    _require(type(result) is dict and result.get("answers_verified") is True
             and result.get("compact_counts_opening_verified") is True
             and result.get("challenge_anchor") == opening.beacon
             and result.get("audit_seed") == opening.seed
             and result.get("report_id") == opening.report_id, "Core did not verify the open Gold audit")
    encoded = result.get("receipt_hex")
    try:
        canonical = type(encoded) is str and 0 < len(encoded) <= 32768 and bytes.fromhex(encoded).hex() == encoded
    except ValueError:
        canonical = False
    _require(canonical, "Core returned no canonical receipt")
    return encoded


def reports_in_block(rules, block, chain, curve, verify, admits, historical):
    """Recover audit work from a locally validated getblock(..., 2) snapshot.

    Dispatch only on the placing block. A follow-up carries no new reports.
    An incomplete activated block must never fall back to a miner opening.
    """
    height = block["height"]
    _require(type(height) is int and height >= 0, "Missing report height")
    if not rules.autonomous_audits_active(height):
        return historical()
    from autonomous_audits import read_inclusion
    from autonomous_deposit import DEPOSIT_TAG, GAPS_DEPOSIT_TAG
    from gold_audit_proof import ASSIGNED_CLAIM_TAG
    from gold_publication import pushed_payload
    from horizon_gold_proof import push

    batch_tag = b"PGN-GOLD-AUDIT-REPORTS-1"
    marks = tuple(b"\x6a" + push(tag) for tag in (
        (DEPOSIT_TAG, GAPS_DEPOSIT_TAG) if rules.payable_gaps_known(block.get("time")) else (DEPOSIT_TAG,)))
    claims, roots, outputs = [], [], []
    for output in block["tx"][0]["vout"]:
        script = bytes.fromhex(output["scriptPubKey"]["hex"])
        if script.startswith(marks):
            _require(output["value"] == 0, "Nonzero deposit")
            outputs.append((0, script))
        elif script.startswith(b"\x6a" + push(ASSIGNED_CLAIM_TAG)):
            claims.append(script.hex())
        elif script.startswith(b"\x6a" + push(batch_tag)):
            roots.append(pushed_payload(script, batch_tag).hex())
    if not claims and not roots and not outputs:
        return ()
    _require(len(claims) == len(roots) == 1, "Missing or duplicate Gold or batch")
    return read_inclusion(curve, rules, height, chain, block["hash"], block["previousblockhash"],
                          claims[0], roots[0], outputs, verify, admits)


def qualify_autonomous(job, curve, answers, verify, preview):
    """Return only exact bytes independently qualified for the active branch."""
    wire = job.assemble(curve, answers, verify)
    encoded = wire.hex()
    checked = preview("pgnpreviewearlyaudit", [None] * 7 + [encoded])
    r = job.draw.report
    _require(type(checked) is dict and checked.get("answers_verified") is True
             and checked.get("autonomous_opening_verified") is True
             and checked.get("request_id") == r.request
             and checked.get("report_id") == r.identity[::-1].hex()
             and checked.get("challenge_anchor") == job.draw.beacon
             and checked.get("receipt_hex") == encoded, "Unconfirmed autonomous receipt")
    return encoded


class OpenReceipts:
    """Receipts verified by Core and waiting for a Gold block: any miner carries them."""

    def __init__(self):
        self._receipts = {}

    def add(self, request, receipt, subject=None):
        """subject: what the receipt settles when it is not its request's Gold (OpenGoldAuditOpening.subject)."""
        self._receipts[request if subject is None else subject] = (request, receipt)

    def settled(self, subject):
        self._receipts.pop(subject, None)

    def collect(self, winner=None, max_bytes=500_000, skip=()):
        """The early_gold_audits witness of the next Gold block, None when there is nothing to carry.
        skip: requests this head must not carry (already audited there, or another Gold's claim)."""
        selected, size, requests = [], 0, set()
        # Core takes a batch in native uint256 order of the requests (memcmp of the internal bytes), each request
        # once: a Gold and a ticket of the same request (rivals on one range) go in two blocks.
        for subject, (request, receipt) in sorted(self._receipts.items(), key=lambda item: (_id(item[1][0]), item[0])):
            if (subject == winner or subject in skip or request in requests
                    or len(selected) == MAX_EARLY_GOLD_RECEIPTS_PER_BLOCK):
                continue
            raw = bytes.fromhex(receipt)
            framed = compact(len(raw)) + raw
            if len(BATCH_TAG) + 9 + size + len(framed) > max_bytes:
                continue
            selected.append((raw, framed))
            requests.add(request)
            size += len(framed)
        if not selected:
            return None
        if len(selected) == 1:
            return selected[0][0].hex()
        return (BATCH_TAG + compact(len(selected)) + b"".join(framed for _, framed in selected)).hex()
