"""M8, pure Python comparison only. No node, persistence, wallet or RPC.

Replace M7's disclosed (count, trace) by a Schnorr proof tied to one audit.
The 100 public leaves are x-only points. Their scalars are derived from the
private CountCommitment leaves and the scientific traces. No raw count, trace
or scalar belongs in an answer. Never use a wallet key for a scientific proof.

This changes count_root semantics. A verifier checks possession of a witness
for a committed point, NOT that the owner chose the right point, that the
auditor personally computed it, or even a KZG opening of a numeric count.
The test-only curve adapter is test_framework.key. No production imports.
"""

from collections import OrderedDict
from dataclasses import dataclass
from functools import lru_cache
from hashlib import sha256
from threading import Lock

from autonomous_opening_proto import DEPOSIT_SIZE, _PublicTree, _pack, _public_nodes, _require
from gold_audit_proof import (GoldReport, MAX_SIGNATURE_BYTES, PARTITION_COUNT, _actor, _digest,
                              _gold_audit_partitions, _leaf, verify_count_opening)
from gold_chain_rules import open_audit_seed, rules_for
from open_gold_audits import choose_answers
from payable_gaps import carries_gaps
from ticket_intent import _id


def _scalar(curve, chain, request, index, sample, owner=None):
    """owner: its address enters the witnesses of a report that carries its payable gaps, so that the 100 points of one
    miner are worth nothing to another: an auditor who computes the ticket finds other points under another name."""
    count, trace = sample
    _pack(sample)
    leaf = _leaf(chain, request, index, str(count), trace.hex())
    # Domain separate from M7, where leaf was public. Rejection, not reduction.
    counter = 0
    while True:
        scalar = (_digest(b"PGN/A2/WITNESS/2", leaf, trace, counter.to_bytes(4, "big")) if owner is None else
                  _digest(b"PGN/A2/WITNESS/3", _actor(owner), leaf, trace, counter.to_bytes(4, "big")))
        if 0 < int.from_bytes(scalar, "big") < curve.ORDER:
            return scalar
        counter += 1


def _report_scalar(curve, report, index, sample):
    return _scalar(curve, report.chain, report.request, index, sample, report.owner if carries_gaps(report) else None)


def centile_point(curve, report, index, sample):
    return curve.compute_xonly_pubkey(_report_scalar(curve, report, index, sample))[0]


def deposit(curve, chain, request, samples, gaps=b"", owner=None):
    """gaps, owner: the encoded payable gaps of the ticket and its miner, for a reservation under their rule."""
    samples = tuple(samples)
    _require(len(samples) == PARTITION_COUNT, "Expected 100 centiles")
    data = b"".join(curve.compute_xonly_pubkey(_scalar(curve, chain, request, i, sample, owner))[0]
                    for i, sample in enumerate(samples)) + gaps
    return _public_nodes(data)[1].hex(), data


@lru_cache(maxsize=1024)  # 3.2 KB each; a refusal raises and is never kept
def _witness_points(lift, data):
    """Whether these bytes are points of the curve never changes. A node read the deposit of every report waiting for
    its block again at each turn: 100 square roots each time, 9 of the 12 seconds a minute its audits thread computed
    (bench zero-doublon46, WIZZ, 20 Dec 2026)."""
    for offset in range(0, len(data), 32):
        _require(lift(data[offset:offset+32]) is not None,
                 "Invalid witness point")


def check_deposit(curve, report, data):
    tree = _PublicTree(report, data)
    _witness_points(curve.secp256k1.GE.from_bytes_xonly, data[:DEPOSIT_SIZE])  # the function: a curve may not be hashable
    return tree


@dataclass(frozen=True)
class Round:
    """Trusted inputs, independent of the receipt. Rankings, bootstrap and solo
    are observations from the canonical draw, never metadata from an auditor.
    The window may widen without changing an already signed answer.
    """
    report: GoldReport
    beacon: str
    challenger: str
    ranked: tuple[str, ...]
    blocks_after_beacon: int = 0
    bootstrap: bool = False
    solo: bool = False
    universal: bool = False

    def __post_init__(self):
        _id(self.beacon)
        _actor(self.challenger)
        _require(rules_for(self.report.chain).open_audits and self.report.owner != self.challenger,
                 "Invalid open audit scope")
        _require(type(self.universal) is bool, "Invalid eligibility")
        _require(type(self.solo) is bool and type(self.bootstrap) is bool and
                 (not self.solo or self.bootstrap), "Solo requires bootstrap")
        _require(type(self.ranked) is tuple and self.report.owner not in self.ranked,
                 "Invalid ranked authors")
        rules_for(self.report.chain).draw.window(self.blocks_after_beacon)

    @property
    def partitions(self):
        r = self.report
        seed = open_audit_seed(r.chain, self.beacon, r.request, r.identity[::-1].hex())
        return _gold_audit_partitions(r, seed, 4)

    def allowed(self, actor):
        _actor(actor)
        window = rules_for(self.report.chain).draw.window(self.blocks_after_beacon)
        return self.universal or (actor != self.challenger and (self.solo or (
            actor != self.report.owner and (self.bootstrap or actor in self.ranked[:window]))))

    def scope(self, actor, slot):
        _require(self.allowed(actor), "Actor outside draw")
        _require(type(slot) is int and slot in (0, 1), "Invalid slot")
        return _digest(b"PGN/A2/SCOPE/2", self.report.owned_leaf, _id(self.beacon),
                       _actor(self.challenger), _actor(actor), bytes([slot]), bytes(self.partitions[slot]))


@dataclass(frozen=True)
class Answer:
    actor: str
    slot: int
    proofs: bytes
    signature: bytes


@dataclass(frozen=True)
class Receipt:
    answers: tuple[Answer, Answer]
    frontier: tuple[str, ...]


def _challenge(scope, index):
    return _digest(b"PGN/A2/PROVE/2", scope, bytes([index]))


def sign_answer(draw, actor, slot, proofs, sign):
    """The actor authenticates all four proofs, independently of the other slot."""
    scope = draw.scope(actor, slot)
    _require(type(proofs) is bytes and len(proofs) == 4 * 64, "Malformed proof vector")
    return Answer(actor, slot, proofs, sign(_digest(b"PGN/A2/ANSWER/2", scope, proofs)))


def answer(curve, draw, actor, slot, samples, sign):
    r = draw.report
    scope = draw.scope(actor, slot)
    proofs = b"".join(curve.sign_schnorr(_report_scalar(curve, r, i, sample), _challenge(scope, i))
                      for i, sample in zip(draw.partitions[slot], samples, strict=True))
    return sign_answer(draw, actor, slot, proofs, sign)


# Checks already passed, as Bitcoin Core's signature cache (CSignatureCache): an answer checked on arrival is not
# checked again when its pair is assembled into a receipt (bench 54, 21 Dec 2026: a block holding 25 reports made
# a 12.5 s audit turn). Only successes are kept; the key holds everything the check reads, so a different curve,
# draw, actor, slot, proof, signature or committed point is checked in full.
_CHECKED, _CHECKED_MAX = OrderedDict(), 8192
_CHECKED_LOCK = Lock()


def _checked_key(curve, scope, item, slot_keys):
    return sha256(b"".join([repr(id(curve)).encode(), scope, item.actor.encode(), bytes([item.slot]), item.proofs,
                            item.signature, b"".join(bytes(k) for k in slot_keys)])).digest()


def _check_answer(curve, draw, item, keys, verify):
    scope = draw.scope(item.actor, item.slot)
    try:
        key = _checked_key(curve, scope, item, keys[item.slot])
    except (TypeError, AttributeError, IndexError):
        key = None
    if key is not None:
        with _CHECKED_LOCK:
            if key in _CHECKED:
                _CHECKED.move_to_end(key)
                return
    _check_answer_fully(curve, draw, item, keys, verify, scope)
    if key is not None:
        with _CHECKED_LOCK:
            _CHECKED[key] = True
            while len(_CHECKED) > _CHECKED_MAX:
                _CHECKED.popitem(last=False)


def _check_answer_fully(curve, draw, item, keys, verify, scope):
    _require(type(item.proofs) is bytes and len(item.proofs) == 4 * 64 and
             type(item.signature) is bytes and 0 < len(item.signature) <= MAX_SIGNATURE_BYTES and
             verify(item.actor, item.signature, _digest(b"PGN/A2/ANSWER/2", scope, item.proofs)),
             "Invalid actor signature")
    for pos, index in enumerate(draw.partitions[item.slot]):
        proof = item.proofs[pos*64:(pos+1)*64]
        _require(curve.verify_schnorr(keys[item.slot][pos], proof, _challenge(scope, index)),
                 "Invalid centile proof")


def assemble(curve, draw, data, answers, verify):
    """Use the current pair preference. Invalid responses cannot displace good ones."""
    proof = check_deposit(curve, draw.report, data).open_sample(draw.partitions)
    keys = verify_count_opening(draw.report.count_root, draw.partitions, proof)
    valid = []
    for item in answers:
        try:
            _check_answer(curve, draw, item, keys, verify)
        except ValueError:
            continue
        valid.append(dict(actor=item.actor, slot=item.slot, signature=item))
    chosen = choose_answers(draw, valid, solo=draw.solo or draw.universal)
    _require(chosen is not None, "No eligible pair of valid answers")
    return Receipt(tuple(entry["signature"] for entry in chosen), proof)


def verify_receipt(curve, draw, receipt, verify):
    """A fresh peer needs no orphan history, owner secret, prior seals or deposit."""
    first, second = receipt.answers
    _require((first.slot, second.slot) == (0, 1), "Need both slots in order")
    _require(draw.universal or draw.solo or first.actor != second.actor, "Need distinct actors")
    keys = verify_count_opening(draw.report.count_root, draw.partitions, receipt.frontier)
    for item in receipt.answers:
        _check_answer(curve, draw, item, keys, verify)
    return True
