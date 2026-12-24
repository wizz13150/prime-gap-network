"""M7 / A2. Offline experiment only, not a consensus or wire-format change.

Input facts: the authenticated report, its interval, the canonical next beacon,
the two assigned actors and, for verification, their previously frozen seals.
The experiment neither chooses these facts nor provides a global clock. An
assembler cannot establish the order of commit/reveal from signatures alone.

A leaf binds a count AND a witness (digest of the ordered prime gaps). Having
the witness is transferable. This is intentionally a test of knowledge of a
preimage, not evidence that a specific machine actually computed it.
"""

from dataclasses import dataclass
from hashlib import sha256
from secrets import token_bytes
from struct import Struct

from gold_audit_proof import (CountCommitment, GoldReport, PARTITION_COUNT, TREE_WIDTH,
                              _actor, _digest, _gold_audit_partitions, _leaf, _tree_parent,
                              verify_count_opening)
from gold_chain_rules import open_audit_seed
from payable_gaps import payable_gaps_leaf
from pgn_retention_rule import DOMAIN_START, minimum_gap
from ticket_intent import _id

# Same deterministic range and bases as prime_gap_native/pgn_mr96.cuh.
_MR_LIMIT = 3317044064679887385961981
_BASES = (2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41)
_SAMPLE = Struct("<Q32s")
_PER_SLOT = 4
REVEAL_SIZE = 32 + _PER_SLOT * _SAMPLE.size
SEAL_SIZE = 32 + 64  # digest and a test Schnorr signature
DEPOSIT_SIZE = PARTITION_COUNT * 32


def _require(ok, message):
    if not ok:
        raise ValueError(message)


def _prime(n):
    """Odd candidates in the reference domain only. Never fall back to a PRP."""
    _require(DOMAIN_START <= n < _MR_LIMIT, "Outside deterministic MR13 domain")
    if any(n % p == 0 for p in _BASES):
        return False
    odd = n - 1
    shifts = (odd & -odd).bit_length() - 1
    odd >>= shifts
    for p in _BASES:
        x = pow(p, odd, n)
        if x == 1 or x == n - 1:
            continue
        for _ in range(shifts - 1):
            x = x * x % n
            if x == n - 1:
                break
        else:
            return False
    return True


def _next_prime(n):
    n |= 1
    while not _prime(n):
        n += 2
    return n


def _pair(left, right):
    return left.to_bytes(12, "big") + right.to_bytes(12, "big")


def compute_centile(start, end, index):
    """Slow reference. Attribute each gap to its lower prime, even across a seam.

    Count retained merit-21 gaps, but hash ALL consecutive pairs, including
    unretained ones. Hashing only the published qualifying records would give
    an empty, guessable witness whenever the retained count is zero.
    """
    _require(type(index) is int and 0 <= index < PARTITION_COUNT, "Invalid centile")
    _require(type(start) is int and type(end) is int and DOMAIN_START <= start < end <= _MR_LIMIT
             and end - start >= PARTITION_COUNT, "Invalid reference interval")
    lo = start + (end - start) * index // PARTITION_COUNT
    hi = start + (end - start) * (index + 1) // PARTITION_COUNT
    trace = sha256(b"PGN/A2/ALL-GAPS/1\0" + _pair(lo, hi))
    first_threshold = minimum_gap(lo, "21")
    lower = _next_prime(lo)
    count = 0
    while lower < hi:
        upper = _next_prime(lower + 2)
        trace.update(_pair(lower, upper))
        if upper - lower >= first_threshold and upper - lower >= minimum_gap(lower, "21"):
            count += 1
        lower = upper
    return count, trace.digest()


def _pack(sample):
    count, trace = sample
    _require(type(count) is int and 0 <= count < 1 << 64
             and type(trace) is bytes and len(trace) == 32, "Invalid scientific witness")
    return _SAMPLE.pack(count, trace)


def deposit(chain, request, samples):
    """Only the root and 100 leaf hashes leave the owner. No secret salt."""
    samples = tuple(samples)
    _require(len(samples) == PARTITION_COUNT, "Expected 100 centiles")
    for value in samples:
        _pack(value)
    tree = CountCommitment(chain, request, tuple(str(n) for n, _ in samples),
                           salts=tuple(trace.hex() for _, trace in samples))
    return tree.root, b"".join(tree._tree[TREE_WIDTH:TREE_WIDTH + PARTITION_COUNT])


def _public_nodes(data):
    """Tree layout shared by the M7 baseline and the M8 experiment. Whatever follows the points is the list of the
    payable gaps (payable_gaps.py): it takes the first leaf after them."""
    _require(type(data) is bytes and len(data) >= DEPOSIT_SIZE, "Incomplete deposit")
    data, gaps = data[:DEPOSIT_SIZE], data[DEPOSIT_SIZE:]
    tree = [b""] * TREE_WIDTH
    tree.extend(data[i:i + 32] for i in range(0, len(data), 32))
    tree.extend([_digest(b"PGN/GOLD/AUDIT-PAD/1")] * (TREE_WIDTH - PARTITION_COUNT))
    if gaps:
        tree[TREE_WIDTH + PARTITION_COUNT] = payable_gaps_leaf(gaps)
    for i in range(TREE_WIDTH - 1, 0, -1):
        tree[i] = _tree_parent(tree[2 * i], tree[2 * i + 1])
    return tree


class _PublicTree(CountCommitment):
    """Rebuild CountCommitment's tree from hashes only; inherit its exact open_sample."""

    def __init__(self, report, data):
        self.chain, self.request = report.chain, report.request
        self._tree = _public_nodes(data)
        _require(self.root == report.count_root, "Deposit differs from anchored report")


@dataclass(frozen=True)
class Draw:
    """Actors are the externally assigned pair. Eligibility is outside this experiment."""

    report: GoldReport
    beacon: str
    actors: tuple[str, str]

    def __post_init__(self):
        _require(type(self.actors) is tuple and len(self.actors) == 2, "Two slot assignments required")
        for actor in self.actors:
            _actor(actor)
        _id(self.beacon)

    @property
    def partitions(self):
        r = self.report
        seed = open_audit_seed(r.chain, self.beacon, r.request, r.identity[::-1].hex())
        return _gold_audit_partitions(r, seed, _PER_SLOT)

    def scope(self, slot):
        _require(type(slot) is int and slot in (0, 1), "Invalid slot")
        return _digest(b"PGN/A2/SCOPE/1", self.report.owned_leaf, _id(self.beacon),
                       *map(_actor, self.actors), bytes([slot]), bytes(self.partitions[slot]))


def _message(scope, digest):
    return _digest(b"PGN/A2/SIGN/1", scope, digest)


def seal(draw, slot, samples, sign):
    """Send only the signed seal now. Retain the second return value privately."""
    scope = draw.scope(slot)
    payload = token_bytes(32) + b"".join(_pack(value) for value in samples)
    _require(len(payload) == REVEAL_SIZE, "Expected four ordered samples")
    digest = _digest(b"PGN/A2/SEAL/1", scope, payload)
    signature = sign(_message(scope, digest))
    _require(type(signature) is bytes and len(signature) == 64, "Invalid signature size")
    return digest + signature, payload


def freeze(draw, seals, verify):
    """Authenticate both seals before any reveal. Caller must pin this exact pair."""
    seals = tuple(seals)
    _require(len(seals) == 2, "Both commitments required")
    for slot, item in enumerate(seals):
        _require(type(item) is bytes and len(item) == SEAL_SIZE, "Malformed seal")
        message = _message(draw.scope(slot), item[:32])
        _require(verify(draw.actors[slot], item[32:], message), "Invalid seal signature")
    return b"".join(seals)


def _verify_frozen(draw, frozen, verify):
    _require(type(frozen) is bytes and len(frozen) == 2 * SEAL_SIZE, "Missing frozen seals")
    freeze(draw, (frozen[:SEAL_SIZE], frozen[SEAL_SIZE:]), verify)


def reveal(draw, slot, private, frozen, verify):
    """An honest signer releases its opening only after checking both seals."""
    _verify_frozen(draw, frozen, verify)
    _check_reveal(draw, slot, private, frozen)
    return private


def _check_reveal(draw, slot, value, frozen):
    _require(type(value) is bytes and len(value) == REVEAL_SIZE, "Invalid reveal size")
    digest = _digest(b"PGN/A2/SEAL/1", draw.scope(slot), value)
    offset = slot * SEAL_SIZE
    _require(type(frozen) is bytes and digest == frozen[offset:offset + 32], "Reveal differs from prior seal")


def disclosed_samples(value):
    """Public once revealed. A new signer can repackage these exact preimages."""
    _require(type(value) is bytes and len(value) == REVEAL_SIZE, "Invalid reveal size")
    return tuple(_SAMPLE.iter_unpack(value[32:]))


def assemble(draw, data, frozen, reveals, verify):
    """Any peer with the deposit, frozen pair and two public reveals can assemble."""
    proof = _PublicTree(draw.report, data).open_sample(draw.partitions)
    first, second = reveals
    _check_reveal(draw, 0, first, frozen)
    _check_reveal(draw, 1, second, frozen)
    receipt = first + second + bytes.fromhex("".join(proof))
    verify_receipt(draw, frozen, receipt, verify)
    return receipt


def verify_receipt(draw, frozen, receipt, verify):
    """Verify using the anchored report and prior seals, without the 100 leaves."""
    _verify_frozen(draw, frozen, verify)
    # The frontier has at most one sibling per level per sampled leaf, plus the leaves.
    size = 2 * REVEAL_SIZE
    max_proof = 2 * _PER_SLOT * TREE_WIDTH.bit_length() * 32
    _require(type(receipt) is bytes and size < len(receipt) <= size + max_proof
             and (len(receipt) - size) % 32 == 0, "Invalid receipt size")
    proof = tuple(receipt[i:i + 32].hex() for i in range(size, len(receipt), 32))
    r, parts = draw.report, draw.partitions
    expected = verify_count_opening(r.count_root, parts, proof)
    for slot, indices in enumerate(parts):
        value = receipt[slot * REVEAL_SIZE:(slot + 1) * REVEAL_SIZE]
        _check_reveal(draw, slot, value, frozen)
        for index, (count, trace), leaf in zip(indices, disclosed_samples(value), expected[slot], strict=True):
            _require(_leaf(r.chain, r.request, index, str(count), trace.hex()) == leaf,
                     "Answer does not open the sampled leaf")
    return True
