"""Encode a grouped audit payment for the native Gold template.

The publisher supplies verified, already allocated wallet totals. The first
page carries the branch-scoped approvals. Later pages open the same tree.
Core verifies the reserve, approvals and cursor independently.
"""
from collections import Counter
from dataclasses import dataclass
from hashlib import sha256
from struct import pack

from gold_audit_dialogue import serialize
from horizon_gold_proof import compact, push


TAG = b"PGN-AUDIT-PAYOUT-PAGE-3"
FRONTIER_TAG = b"PGN-AUDIT-PAYOUT-FRONTIER-4"
MAX_AUTHORIZATION_BYTES = 16384


def _hash(tag, *fields):
    prefix = sha256(tag).digest()
    inner = sha256(prefix + prefix)
    for field in fields:
        inner.update(field)
    return sha256(inner.digest()).digest()


@dataclass(frozen=True)
class _Node:
    total: int
    digest: bytes
    first: bytes
    last: bytes

    def wire(self):
        return pack("<q", self.total) + self.digest + self.first + self.last


_EMPTY = _Node(0, bytes(32), bytes(32), bytes(32))


def reconcile_verified_slots(*sources):
    """Join branch-qualified (request, slot, payee) rows across their sources."""
    slots = {}
    for source in sources:
        for request, slot, payee in source:
            if (type(request) is not bytes or len(request) != 32 or not any(request)
                    or type(slot) is not int or slot not in (0, 1)
                    or type(payee) is not bytes or not payee or len(payee) > 10000
                    or payee.startswith(b"\x6a")):
                raise ValueError("Invalid verified audit credit")
            key = request, slot
            if slots.setdefault(key, payee) != payee:
                raise ValueError("Verified sources disagree on the audit payee")
    return slots


def _merge(left, right):
    if not left.total:
        if right.total:
            raise ValueError("Only trailing payment pages can be empty")
        return _EMPTY
    if right.total and left.last >= right.first:
        raise ValueError("Payment destinations must be distinct")
    return _Node(left.total + right.total, _hash(b"PGN/audit-payout/node/3", left.wire(), right.wire()),
                 left.first, right.last if right.total else left.last)


class AuditPaymentPages:
    @classmethod
    def from_verified_slots(cls, slots, pot, page_outputs):
        """Preserve the native per-slot rounding before grouping by payee."""
        if not slots or type(pot) is not int or not 0 < pot < 1 << 63:
            raise ValueError("Expected verified audit credits and an available pot")
        share, remainder = divmod(pot, len(slots))
        credits = Counter()
        tag = sha256(b"PGN/audit-payout/slots/3").digest()
        slot_digest = sha256(tag + tag + pack("<Q", len(slots)))
        # Native uint256 comparison sorts serialized bytes, then the slot.
        for ordinal, (request, slot) in enumerate(sorted(slots)):
            payee = slots[request, slot]
            slot_digest.update(request + bytes((slot,)) + serialize(payee))
            amount = share + (ordinal < remainder)
            if amount:
                credits[payee] += amount
        return cls(credits.items(), pot, page_outputs,
                   credit_root=sha256(slot_digest.digest()).digest(), credited_slots=len(slots))

    def __init__(self, credits, pot, page_outputs, *, credit_root, credited_slots):
        if type(pot) is not int or not 0 < pot < 1 << 63 or type(page_outputs) is not int or not 0 < page_outputs <= 65535:
            raise ValueError("Expected the authenticated pot and page size")
        ordered = []
        seen = set()
        total = 0
        for script, amount in credits:
            if (type(script) is not bytes or not script or len(script) > 10000 or script.startswith(b"\x6a")
                    or script in seen or type(amount) is not int or not 0 < amount <= pot - total):
                raise ValueError("Expected distinct spendable scripts with positive exact credit")
            seen.add(script)
            ordered.append((_hash(b"PGN/audit-payout/recipient/3", serialize(script)), script, amount))
            total += amount
        if total != pot:
            raise ValueError("Audit payment outputs must conserve the exact pot")
        if (type(credit_root) is not bytes or len(credit_root) != 32 or not any(credit_root)
                or type(credited_slots) is not int or not len(ordered) <= credited_slots < 1 << 64):
            raise ValueError("Expected the committed audit slots behind the credits")
        ordered.sort()
        self.recipients, self.pot, self.page_outputs = len(ordered), pot, page_outputs
        self.credit_root, self.credited_slots = credit_root, credited_slots
        self._payments = [ordered[i:i + page_outputs] for i in range(0, len(ordered), page_outputs)]
        leaves = []
        for index, rows in enumerate(self._payments):
            outputs = b"".join(pack("<q", amount) + serialize(script) for _, script, amount in rows)
            digest = _hash(b"PGN/audit-payout/page/3", pack("<Q", index * page_outputs),
                           compact(len(rows)), outputs)
            leaves.append(_Node(sum(row[2] for row in rows), digest, rows[0][0], rows[-1][0]))
        width = 1 << (len(leaves) - 1).bit_length()
        self._tree = [leaves + [_EMPTY] * (width - len(leaves))]
        while len(self._tree[-1]) > 1:
            nodes = self._tree[-1]
            self._tree.append([_merge(nodes[i], nodes[i + 1]) for i in range(0, len(nodes), 2)])
        self.root = self._tree[-1][0].digest

    def signing_work(self, cutoff_golds):
        if type(cutoff_golds) is not int or not 0 < cutoff_golds < 1 << 64:
            raise ValueError("Expected a valid audit cutoff")
        return _hash(b"PGN/audit-payout/plan/3", pack("<QQ", cutoff_golds, self.recipients),
                     self.root, pack("<qQ", self.pot, self.credited_slots), self.credit_root)

    def _frontier(self, first, after_last, level, index):
        low, high = index << level, (index + 1) << level
        if high <= first or low >= after_last:
            yield self._tree[level][index].wire()
        elif low < first or high > after_last:
            yield from self._frontier(first, after_last, level - 1, index * 2)
            yield from self._frontier(first, after_last, level - 1, index * 2 + 1)

    def for_gold(self, page, *, page_count=1, cutoff_golds=None, approvals=(), frontier=False):
        if (type(page) is not int or type(page_count) is not int or page < 0
                or page_count <= 0 or page + page_count > len(self._payments)):
            raise ValueError("Audit payout pages are outside the certified plan")
        approvals = tuple(approvals)
        opening = page == 0
        if opening != (cutoff_golds is not None) or opening != bool(approvals):
            raise ValueError("Only the first payment page carries approvals and cutoff")
        fragments = [compact(page_count)]
        if frontier:
            boundary = tuple(self._frontier(page, page + page_count, len(self._tree) - 1, 0))
            fragments.extend((compact(len(boundary)), *boundary))
        payments = []
        for index in range(page, page + page_count):
            rows = self._payments[index]
            if not frontier:
                fragments.append(compact(len(rows)))
                fragments.extend(nodes[(index >> level) ^ 1].wire() for level, nodes in enumerate(self._tree[:-1]))
            payments.extend(dict(script=script.hex(), amount_atomic=str(amount)) for _, script, amount in rows)
        body = b"".join(fragments)
        if opening:
            self.signing_work(cutoff_golds)
            prior = -1
            for index, signature in approvals:
                if type(index) is not int or index <= prior or type(signature) is not bytes or not signature:
                    raise ValueError("Expected ascending, distinct nonempty audit approval signatures")
                prior = index
            votes = b"".join(compact(index) + serialize(signature) for index, signature in approvals)
            body = (pack("<Q", cutoff_golds) + compact(self.recipients) + self.root
                    + pack("<Q", self.credited_slots) + self.credit_root + body + compact(len(approvals)) + votes)
        if len(body) > MAX_AUTHORIZATION_BYTES:
            raise ValueError("Audit settlement authorization exceeds the native script budget")
        tag = FRONTIER_TAG if frontier else TAG
        return dict(authorization=(b"\x6a" + push(tag) + push(body)).hex(), payments=payments)
