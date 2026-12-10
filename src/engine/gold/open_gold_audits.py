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

    def __post_init__(self):
        _open_chain(self.report.chain)
        _require(self.report.assigned_ticket is not None, "An issuer-free Gold carries its own reservation")
        _require(self.challenger != self.report.owner, "The miner cannot open its own audit")
        for value in (self.beacon, self.nonce):
            _id(value)
        _require(type(self.opening) is str and len(self.opening) == 322 and self.opening.startswith("4b"),
                 "Expected the compact count opening of eight centiles")
        bytes.fromhex(self.opening)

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
        return self.report.claim(self.acknowledgement)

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
                    acknowledgement=self.acknowledgement, opening=self.opening)

    @classmethod
    def from_wire(cls, wire):
        _require(type(wire) is dict, "Malformed open audit opening")
        try:
            report = GoldReport(wire["chain"], wire["request"], wire["range"], wire["round"], wire["owner"],
                                wire["count_root"], wire["scientific_root"], wire["ticket"])
            return cls(report, wire["beacon"], wire["challenger"], wire["nonce"], wire["pledge"],
                       wire["acknowledgement"], wire["opening"])
        except (KeyError, TypeError) as error:
            raise OpenGoldAuditError("Malformed open audit opening") from error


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


class OpenReceipts:
    """Receipts verified by Core and waiting for a Gold block: any miner carries them."""

    def __init__(self):
        self._receipts = {}

    def add(self, request, receipt):
        self._receipts[request] = receipt

    def settled(self, request):
        self._receipts.pop(request, None)

    def collect(self, winner=None, max_bytes=500_000, skip=()):
        """The early_gold_audits witness of the next Gold block, None when there is nothing to carry.
        skip: requests this head must not carry (already audited there, or another Gold's claim)."""
        selected, size = [], 0
        # Core takes a batch in native uint256 order of the requests (memcmp of the internal bytes).
        for request, receipt in sorted(self._receipts.items(), key=lambda item: _id(item[0])):
            if request == winner or request in skip or len(selected) == MAX_EARLY_GOLD_RECEIPTS_PER_BLOCK:
                continue
            raw = bytes.fromhex(receipt)
            framed = compact(len(raw)) + raw
            if len(BATCH_TAG) + 9 + size + len(framed) > max_bytes:
                continue
            selected.append((raw, framed))
            size += len(framed)
        if not selected:
            return None
        if len(selected) == 1:
            return selected[0][0].hex()
        return (BATCH_TAG + compact(len(selected)) + b"".join(framed for _, framed in selected)).hex()
