"""Build Gold coordination proofs using the miner's local signer."""

from base64 import b64decode, b64encode
from dataclasses import dataclass
from hashlib import sha256
from secrets import token_bytes
import struct

from gold_chain_rules import open_audit_seed, rules_for
from horizon_gold_proof import canonical_hex, compact, push
from horizon_gold_publications import Reader
from report_commitment import audit_partitions, decimal
from ticket_intent import _id, _script, _tagged_hash, scoped_audit_challenge


@dataclass(frozen=True)
class EarlyAuditScope:
    chain: str
    head: str
    request: str
    owner: str
    challenger: str

    def digest(self, suffix, *identities):
        frame = _id(self.chain) + _id(self.head) + _id(self.request)
        frame += _script(self.owner) + _script(self.challenger)
        return _tagged_hash(f"PGN/GOLD/EARLY-AUDIT-{suffix}/1",
                            frame + b"".join(map(_id, identities)))

    def pledge(self, seal):
        return scoped_audit_challenge(self.chain, self.digest("PLEDGE", seal),
                                      self.head, self.challenger)

    def acknowledgement(self, seal, report):
        return scoped_audit_challenge(self.chain, self.digest("REPORT", seal, report),
                                      self.head, self.owner)

    def replication(self, seal, report):
        return scoped_audit_challenge(self.chain, self.digest("REPLICA", seal, report),
                                      self.head, self.challenger)


CLAIM_TAG = b"PGN-GOLD-CLAIM-1"
ASSIGNED_CLAIM_TAG = b"PGN-GOLD-CLAIM-2"
RECEIPT_TAG = b"PGN-GOLD-AUDIT-PROOF-1"
ROSETTE_TAG = b"PGN-GOLD-ROSETTE-CLAIMS-1"
PARTITION_COUNT = 100
TREE_WIDTH = 128
MAX_GOLD_SCRIPT_BYTES = 1_000_000
MAX_SCRIPT_WORK_BYTES = 512
MAX_SIGNATURE_BYTES = 10000
MAX_GOLD_CLAIM_HEX = 2 * (MAX_SIGNATURE_BYTES + MAX_SCRIPT_WORK_BYTES + 650)
MAX_REPORT_BATCH = 1 << 16
MAX_EARLY_GOLD_RECEIPTS_PER_BLOCK = 2_500

# Core allows 2 MB a block, audit witness included (MAX_BLOCK_SERIALIZED_SIZE; 500 KB of base bytes before Beta 144).
# Reserve every possible audit payout output (128, with an amount and a
# CompactSize-prefixed script) plus the remaining header and coinbase fields.
GOLD_MAX_BASE_BYTES = 2_000_000
GOLD_BLOCK_RESERVE_BYTES = 4096 + 128 * (8 + 3 + MAX_SCRIPT_WORK_BYTES)
# What the reports of a new batch leave to the Gold proof (about 5 KB, never more than 6 on the bench of 22 Dec 2026),
# to the answers of the reports before (0.6 KB each) and to the rosettes. The longest proof accepted anywhere, 262 KB,
# left room for 42 reports, while 25 miners finish 70 tickets in ten minutes. Measured on the real chain (23 Dec 2026):
# 80 rosettes a block (432 bytes each in their short form), 3.7 KB a report and 2.5 KB for the receipt of its two
# audits. About 310 reports fit with them.
GOLD_BATCH_REST_BYTES = 768 * 1024


def publication_receipt_budget(proof, claim):
    return max(0, GOLD_MAX_BASE_BYTES - GOLD_BLOCK_RESERVE_BYTES
               - (len(proof) + len(claim)) // 2)


def _digest(domain, *pieces):
    return sha256(domain + b"\0" + b"".join(pieces)).digest()


def _field(data):
    return compact(len(data)) + data


def _op_return(tag, data):
    script = b"\x6a" + push(tag) + push(data)
    if len(script) > MAX_GOLD_SCRIPT_BYTES:
        raise ValueError("Gold proof exceeds the native script budget")
    return script.hex()


def _uint(value, bits):
    if type(value) is not int or not 0 <= value < (1 << bits):
        raise ValueError("Invalid Gold numeric field")
    return value


def _actor(script):
    if not isinstance(script, str) or len(script) > MAX_SCRIPT_WORK_BYTES * 2:
        raise ValueError("Invalid Gold signer")
    encoded = _script(script)
    if script.startswith("6a"):
        raise ValueError("Gold signer must be spendable")
    return encoded


def _signature(value):
    if not isinstance(value, str) or len(value) > 4 * ((MAX_SIGNATURE_BYTES + 2) // 3):
        raise ValueError("Invalid Gold signature")
    raw = b64decode(value, validate=True)
    if not 0 < len(raw) <= MAX_SIGNATURE_BYTES or b64encode(raw).decode("ascii") != value:
        raise ValueError("Invalid canonical Gold signature")
    return raw


def _leaf(chain, request, index, count, salt):
    return _digest(b"PGN/GOLD/AUDIT-COUNT/1", _id(chain), _id(request), bytes([index]),
                   canonical_hex(salt, 32), struct.pack("<Q", decimal(count, (1 << 64) - 1)))


def _tree_parent(left, right):
    return _digest(b"PGN/GOLD/AUDIT-TREE/1", left, right)


def _report_parent(left, right):
    return _digest(b"PGN/GOLD/AUDIT-REPORT-BATCH/1", left, right)


class ReportBatch:
    """Merkle commitment to a fixed set of signed reports for one Gold parent.
    owned (chains that audit every report, gold_chain_rules.reports_audited): each leaf names its owner."""

    def __init__(self, reports, owned=False):
        reports = sorted(reports, key=lambda report: _id(report.request))
        if not 0 < len(reports) <= MAX_REPORT_BATCH or len({report.chain for report in reports}) != 1:
            raise ValueError("Expected bounded reports for one Gold chain")
        self.positions = {report.request: position for position, report in enumerate(reports)}
        if len(self.positions) != len(reports):
            raise ValueError("A Gold batch cannot repeat a report")
        width = 1 << (len(reports) - 1).bit_length()
        padding = _digest(b"PGN/GOLD/AUDIT-REPORT-BATCH-PAD/1")
        levels = [[report.owned_leaf if owned else report.identity for report in reports]
                  + [padding] * (width - len(reports))]
        while len(levels[-1]) > 1:
            nodes = iter(levels[-1])
            levels.append([_report_parent(left, right) for left, right in zip(nodes, nodes, strict=True)])
        self._levels = levels
        self.root = levels[-1][0].hex()

    def path_for(self, request):
        position = node = self.positions[request]
        siblings = []
        for level in self._levels[:-1]:
            siblings.append(level[node ^ 1].hex())
            node //= 2
        return position, siblings

    def frontier(self, first, end):
        """The hashes of the largest subtrees lying wholly outside the leaves [first, end), depth-first and left to
        right: with those leaves, exactly what ReportSlice needs to rebuild the root (see ReportSlice)."""
        width = len(self._levels[0])
        if not 0 <= first < end <= len(self.positions):
            raise ValueError("Expected a slice of this batch")
        out = []

        def walk(lo, hi, level):
            if hi <= first or lo >= end:
                out.append(self._levels[level][lo >> level].hex())
            elif hi - lo > 1:
                middle = (lo + hi) // 2
                walk(lo, middle, level - 1)
                walk(middle, hi, level - 1)
        walk(0, width, len(self._levels) - 1)
        return out


class ReportSlice:
    """The leaves [first, first + len(leaves)) of a ReportBatch of total reports, with that batch's frontier outside
    them (ReportBatch.frontier): rebuilds the batch root and the path of each of its own leaves, without the other
    leaves. A block's report batch too large for one relay piece travels as several slices (relay_gold
    PlacedChunkKind), each checked against the root its block's coinbase commits, on its own.
    requests: the request id of each leaf, in order (the batch's order: sorted by request id)."""

    def __init__(self, requests, leaves, first, total, frontier):
        if (type(first) is not int or type(total) is not int or not 0 < total <= MAX_REPORT_BATCH
                or not leaves or len(leaves) != len(requests) or not 0 <= first < first + len(leaves) <= total
                or type(frontier) is not list or len(frontier) > 64):
            raise ValueError("Expected a bounded slice of one report batch")
        width = 1 << (total - 1).bit_length()
        end = first + len(leaves)
        pending = iter(frontier)
        # A purported short final interval may not hide real leaves to its right.
        pad = [_digest(b"PGN/GOLD/AUDIT-REPORT-BATCH-PAD/1")]
        while 1 << (len(pad) - 1) < width:
            pad.append(_report_parent(pad[-1], pad[-1]))
        nodes = {}

        def outside():
            value = next(pending, None)
            if type(value) is not str or len(value) != 64:
                raise ValueError("Expected the slice's frontier")
            node = bytes.fromhex(value)
            if node.hex() != value:
                raise ValueError("Expected the slice's frontier")
            return node

        def walk(lo, hi):
            if hi <= first or lo >= end:
                node = outside()
                if lo >= total and node != pad[(hi - lo).bit_length() - 1]:
                    raise ValueError("Expected batch padding")
            elif hi - lo == 1:
                node = leaves[lo - first]
            else:
                middle = (lo + hi) // 2
                node = _report_parent(walk(lo, middle), walk(middle, hi))
            nodes[lo, hi] = node
            return node
        root = walk(0, width)
        if any(True for _ in pending):
            raise ValueError("Expected the slice's frontier")
        self.positions = {request: first + index for index, request in enumerate(requests)}
        if len(self.positions) != len(requests):
            raise ValueError("A Gold batch cannot repeat a report")
        self._nodes, self._width = nodes, width
        self.root = root.hex()

    def path_for(self, request):
        position = self.positions[request]
        siblings, size = [], 1
        while size < self._width:
            start = (position // size * size) ^ size
            siblings.append(self._nodes[start, start + size].hex())
            size *= 2
        return position, siblings


def _sample_frontier(indices):
    # A canonical depth-first order visits a subtree as a single node when none
    # of the authenticated sample indices lies inside that subtree.
    def walk(node, start, end):
        if end == start + 1 or not any(start <= index < end for index in indices):
            yield node
            return
        middle = (start + end) // 2
        yield from walk(node * 2, start, middle)
        yield from walk(node * 2 + 1, middle, end)
    return tuple(walk(1, 0, TREE_WIDTH))


def _audit_indices(partitions):
    if len(partitions) != 2 or len(partitions[0]) not in (4, 5) or len(partitions[0]) != len(partitions[1]):
        raise ValueError("Gold audit needs two equal partition samples")
    indices = tuple(index for group in partitions for index in group)
    if any(type(index) is not int or not 0 <= index < PARTITION_COUNT for index in indices):
        raise ValueError("Invalid Gold audit partition index")
    if len(set(indices)) != len(indices):
        raise ValueError("Gold audit partitions must be distinct")
    return indices


class CountCommitment:
    """Keep the salts locally until the matching report is finalized."""

    def __init__(self, chain, request, counts, *, salts=None):
        if len(counts) != PARTITION_COUNT:
            raise ValueError("Expected the complete 100 partition report")
        self.chain, self.request = chain, request
        self.salts = tuple(token_bytes(32).hex() for _ in counts) if salts is None else tuple(salts)
        if len(self.salts) != PARTITION_COUNT:
            raise ValueError("Expected 100 count salts")
        self._tree = [b""] * TREE_WIDTH
        self._tree.extend(_leaf(chain, request, i, count, salt)
                          for i, (count, salt) in enumerate(zip(counts, self.salts, strict=True)))
        self._tree.extend([_digest(b"PGN/GOLD/AUDIT-PAD/1")] * (TREE_WIDTH - PARTITION_COUNT))
        for node in range(TREE_WIDTH - 1, 0, -1):
            self._tree[node] = _tree_parent(self._tree[2 * node], self._tree[2 * node + 1])

    @property
    def root(self):
        return self._tree[1].hex()

    def open_for(self, audit):
        if (self.chain, self.request, self.root) != (audit.report.chain, audit.report.request, audit.report.count_root):
            raise ValueError("Audit does not match the local report before opening")
        return self.open_sample(audit.partitions)

    def open_sample(self, partitions):
        return tuple(self._tree[node].hex() for node in _sample_frontier(_audit_indices(partitions)))


def verify_count_opening(root, partitions, opening):
    nodes = _sample_frontier(_audit_indices(partitions))
    if len(opening) != len(nodes):
        raise ValueError("Noncanonical Gold audit opening")
    tree = {node: canonical_hex(value, 32) for node, value in zip(nodes, opening, strict=True)}

    def rebuild(node):
        if node in tree:
            return tree[node]
        return _tree_parent(rebuild(node * 2), rebuild(node * 2 + 1))

    if rebuild(1).hex() != root:
        raise ValueError("Gold audit opening differs from its committed count root")
    return tuple(tuple(tree[TREE_WIDTH + index] for index in group) for group in partitions)


@dataclass(frozen=True)
class GoldReport:
    chain: str
    request: str
    range_number: int
    round_index: int
    owner: str
    count_root: str
    scientific_root: str
    assigned_ticket: str | None = None

    def __post_init__(self):
        _id(self.chain)
        _id(self.request)
        _uint(self.range_number, 64)
        _uint(self.round_index, 32)
        _actor(self.owner)
        if not all(any(canonical_hex(root, 32)) for root in (self.count_root, self.scientific_root)):
            raise ValueError("Gold report roots must be nonzero")
        if self.assigned_ticket is not None:
            if type(self.assigned_ticket) is not str or not 0 < len(self.assigned_ticket) <= MAX_GOLD_CLAIM_HEX:
                raise ValueError("Expected a bounded signed ticket assignment")
            canonical_hex(self.assigned_ticket)

    @property
    def identity(self):
        return _digest(b"PGN/GOLD/AUDIT-REPORT/1", _id(self.chain), _id(self.request),
                       canonical_hex(self.count_root, 32), canonical_hex(self.scientific_root, 32))

    @property
    def owned_leaf(self):
        """Core ReportOwnedLeaf: the batch leaf on a chain that audits every report."""
        return _digest(b"PGN/GOLD/AUDIT-REPORT-OWNED/1", self.identity, sha256(bytes.fromhex(self.owner)).digest())

    def challenge(self, parent):
        return scoped_audit_challenge(self.chain, self.identity[::-1].hex(), parent, self.owner)

    def batch_root(self, position=0, path=(), owned=False):
        if len(path) > 16 or type(position) is not int or not 0 <= position < (1 << len(path)):
            raise ValueError("Invalid Gold report batch position")
        digest = self.owned_leaf if owned else self.identity
        for sibling in path:
            sibling = canonical_hex(sibling, 32)
            left, right = (sibling, digest) if position & 1 else (digest, sibling)
            digest = _report_parent(left, right)
            position >>= 1
        return digest.hex()

    def proof(self, signature, position=0, path=()):
        self.batch_root(position, path)
        output = (canonical_hex(self.count_root, 32) + canonical_hex(self.scientific_root, 32)
                  + struct.pack("<I", position) + compact(len(path)))
        return output + b"".join(canonical_hex(node, 32) for node in path) + _field(_signature(signature))

    def claim(self, signature, position=0, path=()):
        scope = _id(self.request) + struct.pack("<QI", self.range_number, self.round_index) + _actor(self.owner)
        if self.assigned_ticket is not None:
            return _op_return(ASSIGNED_CLAIM_TAG, scope + self.proof(signature, position, path) +
                              canonical_hex(self.assigned_ticket))
        return _op_return(CLAIM_TAG, scope + self.proof(signature, position, path))


def audit_answer_challenge(report, anchor, seed, indices, slot, actor, leaves):
    preimage = b"".join(bytes([index]) + leaf for index, leaf in zip(indices, leaves, strict=True))
    answer = _digest(b"PGN/GOLD/AUDIT-ANSWER/1", _id(report.chain), _id(report.request), _id(anchor),
                     _id(seed), canonical_hex(report.count_root, 32), canonical_hex(report.scientific_root, 32),
                     bytes([slot]), preimage)
    _actor(actor)
    return scoped_audit_challenge(report.chain, answer[::-1].hex(), seed, actor)


def _gold_audit_partitions(report, seed, centiles):
    # Native uint256 displays its internal count-root bytes in reverse.
    return audit_partitions(canonical_hex(report.count_root, 32)[::-1].hex(), seed, centiles=centiles)


@dataclass(frozen=True)
class EarlyGoldAudit:
    report: GoldReport
    scope: EarlyAuditScope
    seed_material: str
    centiles: int = 4

    @property
    def seed_block(self):
        return self.scope.head

    @classmethod
    def from_opening(cls, report, pledge, opening, verify):
        if (type(pledge) is not dict or pledge.keys() != {"anchor", "challenger", "seal", "pledge"}
                or type(opening) is not dict or opening.keys() != {"anchor", "challenger", "nonce", "report"}):
            raise ValueError("Incomplete early Gold audit scope")
        scope = EarlyAuditScope(report.chain, pledge["anchor"], report.request, report.owner, pledge["challenger"])
        seal, nonce = pledge["seal"], opening["nonce"]
        identity = report.identity[::-1].hex()
        if (opening["anchor"] != scope.head or opening["challenger"] != scope.challenger
                or opening["report"] != identity or scope.digest("SEAL", nonce) != seal
                or not verify(scope.challenger, scope.pledge(seal), pledge["pledge"])):
            raise ValueError("Early Gold audit opening differs from the authorized challenge")
        if rules_for(report.chain).open_audits:
            # Issuer-free chains: the anchor is the beacon after the claim, and the samples come from it,
            # never from the challenger's nonce (Core GoldAuditSampleSeed).
            return cls(report, scope, open_audit_seed(report.chain, scope.head, report.request, identity))
        return cls(report, scope, scope.digest("SEED", seal, identity, nonce))

    @property
    def partitions(self):
        return _gold_audit_partitions(self.report, self.seed_material, self.centiles)

    def answer_challenge(self, slot, actor, counts, salts=None):
        if salts is not None or type(slot) is not int or not 0 <= slot < 2:
            raise ValueError("Invalid early Gold sample")
        indices = self.partitions[slot]
        leaves = [_leaf(self.report.chain, self.report.request, index, count, "00" * 32)
                  for index, count in zip(indices, counts, strict=True)]
        return audit_answer_challenge(self.report, self.scope.head, self.seed_material, indices, slot, actor, leaves)


@dataclass(frozen=True)
class GoldAudit:
    report: GoldReport
    report_parent: str
    report_block: str
    report_height: int
    seed_block: str
    seed_material: str
    centiles: int = 5

    def __post_init__(self):
        if self.centiles not in (4, 5):
            raise ValueError("Unsupported Gold audit sample size")
        for block in (self.report_parent, self.report_block, self.seed_block, self.seed_material):
            _id(block)
        if not 0 < _uint(self.report_height, 31) < (1 << 31) - 1 or self.seed_block == self.report_block:
            raise ValueError("Gold audit needs the first confirmed successor of its report")

    @property
    def partitions(self):
        return _gold_audit_partitions(self.report, self.seed_material, self.centiles)

    def _answer(self, slot, actor, leaves):
        return audit_answer_challenge(self.report,self.report_block,self.seed_block,
                                      self.partitions[slot],slot,actor,leaves)

    def answer_challenge(self, slot, actor, computed_counts, salts):
        """Each auditor uses the committed count and salt for each sampled centile."""
        if type(slot) is not int or slot not in (0, 1):
            raise ValueError("Invalid Gold audit slot")
        r = self.report
        leaves = tuple(_leaf(r.chain, r.request, index, count, salt)
                       for index, count, salt in zip(self.partitions[slot], computed_counts, salts, strict=True))
        return self._answer(slot, actor, leaves)

    def _verified_leaves(self, opening):
        return verify_count_opening(self.report.count_root,self.partitions,opening)

    def receipt(self, opening, auditors, signatures, owner_signature, verify, sign, *, position=0, path=()):
        """Verify both signatures against the committed counts before authorizing a receipt."""
        if len(auditors) != 2 or len(signatures) != 2:
            raise ValueError("Gold audit requires two signed slots")
        r = self.report
        owner_proof = r.proof(owner_signature, position, path)
        sigs = tuple(_signature(value) for value in signatures)
        if not verify(r.owner, r.challenge(self.report_parent), owner_signature):
            raise ValueError("Invalid Gold report-owner signature")
        leaves = self._verified_leaves(opening)
        for slot, (actor, signature) in enumerate(zip(auditors, signatures, strict=True)):
            if not verify(actor, self._answer(slot, actor, leaves[slot]), signature):
                raise ValueError("Auditor result differs from the committed count")
        release = _digest(b"PGN/GOLD/AUDIT-RELEASE/1", r.identity, _id(self.report_block),
                          _id(self.seed_block), *(sha256(raw).digest() for raw in sigs))
        release_challenge = scoped_audit_challenge(r.chain, release[::-1].hex(), self.seed_block, r.owner)
        encoded = _id(r.request) + struct.pack("<QIii", r.range_number, r.round_index, self.report_height,
                                               self.report_height + 1)
        encoded += b"".join(_actor(actor) for actor in (r.owner, *auditors))
        encoded += owner_proof
        encoded += compact(len(opening)) + b"".join(canonical_hex(node, 32) for node in opening)
        encoded += b"".join(_field(signature) for signature in sigs)
        encoded += _field(_signature(sign(release_challenge)))
        return encoded


def receipt_batch(entries):
    """Pack already verified receipts in native uint256 order."""
    entries = tuple(entries)
    if not entries or not all(isinstance(entry, bytes) and len(entry) > 96 for entry in entries):
        raise ValueError("Expected bounded verified receipt bodies")
    if len({entry[:32] for entry in entries}) != len(entries):
        raise ValueError("Gold may only settle a report once")
    entries = sorted(entries, key=lambda entry: entry[:32])
    return _op_return(RECEIPT_TAG, compact(len(entries)) + b"".join(entries))


def receipt_batch_bytes(count, body_bytes):
    payload_bytes = len(compact(count)) + body_bytes
    # Even the smallest valid receipt needs OP_PUSHDATA1.
    prefix_bytes = 2 if payload_bytes <= 255 else 3 if payload_bytes <= 65_535 else 5
    return 1 + len(push(RECEIPT_TAG)) + prefix_bytes + payload_bytes


_GAP_PROOF = b"PGN certified gap V1\0", b"PGN certified gap V2\0"
_SMALL_PRIMES = 37, 31, 29, 23, 19, 17, 13, 11, 7, 5, 3, 2  # the smallest one dividing a number is kept


def compact_gap_proof(proof):
    """The same gap certificate without what Core works out by itself (certified-gap-compact-codec.inc): each number
    of the gap divided by a small prime, or composite by the strong test in base 2. About 3,600 bytes become 40.
    Core has always read both forms. Anything unexpected is returned as it is: Core judges it."""
    if not proof.startswith(_GAP_PROOF[0]):
        return proof

    def nodes(reader):
        start = reader.at
        for _ in range(reader.count()):
            reader.integer()
            for _ in range(reader.count()):
                reader.integer(), reader.count(), reader.integer()
                if reader.take(1)[0]:
                    reader.count()
        return reader.at - start

    try:
        reader = Reader(proof)
        reader.take(len(_GAP_PROOF[0]))
        lower, gap = reader.integer(), reader.integer()
        nodes(reader), nodes(reader)
        head, count = proof[len(_GAP_PROOF[0]):reader.at], reader.count()
        if lower < 64 or count != gap - 1:
            return proof
        known = {}
        for prime in _SMALL_PRIMES:
            for index in range(-(lower + 1) % prime, count, prime):
                known[index] = 0, prime
        written, previous = [], 0
        for index in range(count):
            start = reader.at
            witness = reader.take(1)[0], reader.integer()
            if witness != known.get(index, (1, 2)):
                written.append(compact(index + 1 - previous) + proof[start:reader.at])
                previous = index + 1
        reader.end()
    except ValueError:
        return proof
    return min(_GAP_PROOF[1] + head + compact(count) + compact(len(written)) + b"".join(written), proof, key=len)


def rosette_claim(report, evidence):
    """Encode an exact gap certificate anchored to the report's scientific root."""
    opened_roots = evidence.get("rosette_opened_roots")
    expected = report.scientific_root
    roots = b""
    if opened_roots is not None:
        from horizon_gold_candidates import combined_scientific_root

        legacy, membership = opened_roots
        if combined_scientific_root(legacy, membership) != expected:
            raise ValueError("Scientific roots differ from the signed report")
        roots = canonical_hex(legacy, 32) + canonical_hex(membership, 32)
        expected = legacy
    if (evidence.get("verified") is not True or evidence.get("network_accepted") is not False
            or evidence.get("details_root") != expected):
        raise ValueError("Rosette evidence differs from its signed report")
    request = _id(report.request)
    segment = _uint(evidence["segment_index"], 32)
    record = _uint(evidence["record_index"], 64)
    siblings = tuple(canonical_hex(node, 32) for node in evidence["siblings"])
    segment_bytes = canonical_hex(evidence["segment_bytes"])
    scientific = compact_gap_proof(canonical_hex(evidence["scientific_bytes"]))
    if segment >= PARTITION_COUNT or len(siblings) > 32 or not segment_bytes or not scientific:
        raise ValueError("Invalid rosette proof shape")
    encoded_segment = segment | (1 << 31) if roots else segment
    raw = (request + struct.pack("<I", encoded_segment) + compact(record) +
           compact(len(siblings)) + b"".join(siblings) + _field(segment_bytes) + _field(scientific) + roots)
    return (request, segment, record), raw


def rosette_batch(claims):
    """Build the canonical claim set carried by a Gold block."""
    entries = sorted(claims, key=lambda item: item[0])
    if not entries or len({key for key, _ in entries}) != len(entries):
        raise ValueError("Expected distinct rosette claims")
    combined = any(entry[35] & 0x80 for _, entry in entries)
    domain = b"PGN/GOLD-ROSETTE-CLAIMS/2\0" if combined else b"PGN/GOLD-ROSETTE-CLAIMS/1\0"
    payload = (domain + compact(len(entries)) +
               b"".join(entry for _, entry in entries))
    if len(payload) > MAX_GOLD_SCRIPT_BYTES:
        raise ValueError("Rosette claims exceed the native proof limit")
    return _op_return(ROSETTE_TAG, payload)
