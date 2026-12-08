"""Audit payment pages for a Gold block: certified_audit_pages.

The audit pot is split per verified slot, grouped by payee and cut into pages. Each page
travels with its path to one tree root, and Core checks that path. This test rebuilds the
root from each page the way a verifier would, with its own code, so a page that does not
lead to the signed root is caught. It also checks the exact split of the pot and every
refusal. (Code audit I13: the module had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_certified_audit_pages.py
"""
from collections import Counter
from hashlib import sha256
import os
from pathlib import Path
from struct import pack, unpack_from
import sys
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from certified_audit_pages import (FRONTIER_TAG, MAX_AUTHORIZATION_BYTES, TAG, AuditPaymentPages,  # noqa: E402
                                   reconcile_verified_slots)

ROOT_OF_CREDITS = bytes(range(1, 33))


def payee(n):
    return b"\x00\x14" + bytes([0xa0 + n % 16, n // 16 + 0xb0]) * 10


def request(n):
    return bytes([n % 255 + 1]) + b"\xee" * 31


# ---- an independent verifier -------------------------------------------------------------

def tagged(tag, *fields):
    prefix = sha256(tag).digest()
    return sha256(sha256(prefix + prefix + b"".join(fields)).digest()).digest()


def compact_bytes(n):
    if n < 253:
        return bytes([n])
    return b"\xfd" + n.to_bytes(2, "little") if n <= 0xffff else b"\xfe" + n.to_bytes(4, "little")


def read_compact(data, at):
    first = data[at]
    if first < 253:
        return first, at + 1
    size = {253: 2, 254: 4, 255: 8}[first]
    return int.from_bytes(data[at + 1:at + 1 + size], "little"), at + 1 + size


def read_push(data, at):
    op = data[at]
    if op <= 75:
        return data[at + 1:at + 1 + op], at + 1 + op
    size_bytes = {0x4c: 1, 0x4d: 2, 0x4e: 4}[op]
    size = int.from_bytes(data[at + 1:at + 1 + size_bytes], "little")
    start = at + 1 + size_bytes
    return data[start:start + size], start + size


def unwrap(authorization):
    script = bytes.fromhex(authorization)
    assert script[0] == 0x6a
    tag, at = read_push(script, 1)
    body, end = read_push(script, at)
    assert end == len(script)
    return tag, body


EMPTY = (0, bytes(32), bytes(32), bytes(32))


def wire(node):
    return pack("<q", node[0]) + node[1] + node[2] + node[3]


def merge(left, right):
    if not left[0]:
        assert not right[0], "an empty page before a full one"
        return EMPTY
    assert not right[0] or left[3] < right[2], "payees out of order between pages"
    return (left[0] + right[0], tagged(b"PGN/audit-payout/node/3", wire(left), wire(right)),
            left[2], right[3] if right[0] else left[3])


def leaf(index, page_outputs, payments):
    rows = [(bytes.fromhex(p["script"]), int(p["amount_atomic"])) for p in payments]
    outputs = b"".join(pack("<q", amount) + compact_bytes(len(script)) + script for script, amount in rows)
    keys = [tagged(b"PGN/audit-payout/recipient/3", compact_bytes(len(s)) + s) for s, _ in rows]
    assert keys == sorted(keys) and len(set(keys)) == len(keys)
    digest = tagged(b"PGN/audit-payout/page/3", pack("<Q", index * page_outputs), compact_bytes(len(rows)), outputs)
    return (sum(a for _, a in rows), digest, keys[0], keys[-1])


def root_from_page(pages, index, certificate):
    """Rebuild the root from one non-frontier page certificate."""
    tag, body = unwrap(certificate["authorization"])
    assert tag == TAG
    at = 0
    if index == 0:
        at = 8
        _, at = read_compact(body, at)
        at += 32 + 8 + 32
    count, at = read_compact(body, at)
    assert count == 1
    rows, at = read_compact(body, at)
    assert rows == len(certificate["payments"])
    node = leaf(index, pages.page_outputs, certificate["payments"])
    level = 0
    while at + 104 <= len(body) and (index != 0 or level < depth(pages)):
        if index == 0 and level == depth(pages):
            break
        total, = unpack_from("<q", body, at)
        sibling = (total, body[at + 8:at + 40], body[at + 40:at + 72], body[at + 72:at + 104])
        at += 104
        node = merge(node, sibling) if not (index >> level) & 1 else merge(sibling, node)
        level += 1
        if level == depth(pages):
            break
    assert level == depth(pages)
    return node[1], body[at:]


def depth(pages):
    count = -(-pages.recipients // pages.page_outputs)
    return (count - 1).bit_length()


# ---- tests ------------------------------------------------------------------------------

class Reconcile(unittest.TestCase):
    def test_sources_join_on_request_and_slot(self):
        a = [(request(1), 0, payee(1)), (request(1), 1, payee(2))]
        b = [(request(1), 0, payee(1)), (request(2), 0, payee(3))]
        self.assertEqual(reconcile_verified_slots(a, b), {(request(1), 0): payee(1), (request(1), 1): payee(2),
                                                          (request(2), 0): payee(3)})

    def test_two_sources_that_disagree_on_a_payee_are_refused(self):
        with self.assertRaisesRegex(ValueError, "disagree"):
            reconcile_verified_slots([(request(1), 0, payee(1))], [(request(1), 0, payee(2))])

    def test_malformed_credits_are_refused(self):
        for row in ((request(1)[:31], 0, payee(1)), (bytes(32), 0, payee(1)), (request(1).hex(), 0, payee(1)),
                    (request(1), 2, payee(1)), (request(1), True, payee(1)), (request(1), -1, payee(1)),
                    (request(1), 0, b""), (request(1), 0, b"\x6a\x01\x00"), (request(1), 0, b"\x51" * 10001),
                    (request(1), 0, payee(1).hex())):
            with self.subTest(row=repr(row)[:60]), self.assertRaisesRegex(ValueError, "Invalid verified"):
                reconcile_verified_slots([row])


class PotSplit(unittest.TestCase):
    def test_the_pot_is_split_per_slot_then_grouped_by_payee(self):
        slots = {(request(1), 0): payee(1), (request(1), 1): payee(2), (request(2), 0): payee(1)}
        pages = AuditPaymentPages.from_verified_slots(slots, 1000, 10)
        paid = Counter()
        for p in pages.for_gold(0, cutoff_golds=5, approvals=[(0, b"s")])["payments"]:
            paid[bytes.fromhex(p["script"])] += int(p["amount_atomic"])
        # 1000 = 334 + 333 + 333; the extra unit goes to the first slot in native order.
        self.assertEqual(paid, {payee(1): 334 + 333, payee(2): 333})
        self.assertEqual((pages.recipients, pages.credited_slots), (2, 3))

    def test_the_remainder_follows_native_slot_order_not_input_order(self):
        slots = {(request(3), 1): payee(3), (request(3), 0): payee(2), (request(2), 0): payee(1)}
        reversed_input = dict(reversed(list(slots.items())))
        one = AuditPaymentPages.from_verified_slots(slots, 11, 10)
        two = AuditPaymentPages.from_verified_slots(reversed_input, 11, 10)
        self.assertEqual((one.root, one.credit_root), (two.root, two.credit_root))
        paid = {bytes.fromhex(p["script"]): int(p["amount_atomic"])
                for p in one.for_gold(0, cutoff_golds=1, approvals=[(0, b"s")])["payments"]}
        # Sorted slots: request(2)/0, request(3)/0, request(3)/1; 11 = 4 + 4 + 3.
        self.assertEqual(paid, {payee(1): 4, payee(2): 4, payee(3): 3})

    def test_a_pot_smaller_than_the_slots_pays_only_the_first_ones(self):
        slots = {(request(n), 0): payee(n) for n in range(1, 6)}
        pages = AuditPaymentPages.from_verified_slots(slots, 3, 10)
        self.assertEqual(pages.recipients, 3)
        self.assertEqual(pages.credited_slots, 5)
        self.assertEqual(sum(int(p["amount_atomic"]) for p in
                             pages.for_gold(0, cutoff_golds=1, approvals=[(0, b"s")])["payments"]), 3)

    def test_the_credit_root_commits_to_every_payee(self):
        slots = {(request(1), 0): payee(1), (request(2), 0): payee(2)}
        changed = {(request(1), 0): payee(1), (request(2), 0): payee(3)}
        self.assertNotEqual(AuditPaymentPages.from_verified_slots(slots, 10, 10).credit_root,
                            AuditPaymentPages.from_verified_slots(changed, 10, 10).credit_root)

    def test_no_slots_or_no_pot_is_refused(self):
        slots = {(request(1), 0): payee(1)}
        for args in (({}, 10), (slots, 0), (slots, 1 << 63), (slots, 10.0), (slots, True)):
            with self.subTest(args=repr(args)[:50]), self.assertRaises(ValueError):
                AuditPaymentPages.from_verified_slots(args[0], args[1], 10)


class Construction(unittest.TestCase):
    def make(self, credits, pot=None, page_outputs=10, credit_root=ROOT_OF_CREDITS, credited_slots=None):
        credits = list(credits)
        return AuditPaymentPages(credits, sum(a for _, a in credits) if pot is None else pot, page_outputs,
                                 credit_root=credit_root,
                                 credited_slots=len(credits) if credited_slots is None else credited_slots)

    def test_every_refusal(self):
        good = [(payee(1), 5), (payee(2), 5)]
        cases = {
            "same payee twice": dict(credits=[(payee(1), 5), (payee(1), 5)]),
            "empty script": dict(credits=[(b"", 5), (payee(2), 5)]),
            "data carrier script": dict(credits=[(b"\x6a\x00", 5), (payee(2), 5)]),
            "script too long": dict(credits=[(b"\x51" * 10001, 5), (payee(2), 5)]),
            "zero amount": dict(credits=[(payee(1), 0), (payee(2), 10)], pot=10),
            "bool amount": dict(credits=[(payee(1), True), (payee(2), 9)], pot=10),
            "more than the pot": dict(credits=good, pot=9),
            "less than the pot": dict(credits=good, pot=11),
            "no page size": dict(credits=good, page_outputs=0),
            "page too large": dict(credits=good, page_outputs=65536),
            "zero credit root": dict(credits=good, credit_root=bytes(32)),
            "short credit root": dict(credits=good, credit_root=ROOT_OF_CREDITS[:31]),
            "fewer slots than payees": dict(credits=good, credited_slots=1),
        }
        for name, case in cases.items():
            with self.subTest(name), self.assertRaises(ValueError):
                self.make(**case)

    def test_the_same_credits_in_another_order_give_the_same_root(self):
        credits = [(payee(n), n) for n in range(1, 30)]
        self.assertEqual(self.make(credits, page_outputs=4).root, self.make(credits[::-1], page_outputs=4).root)

    def test_any_changed_amount_changes_the_root(self):
        credits = [(payee(n), 10) for n in range(1, 9)]
        other = credits[:3] + [(payee(4), 9), (payee(5), 11)] + credits[5:]
        self.assertNotEqual(self.make(credits, page_outputs=3).root, self.make(other, page_outputs=3).root)


class Pages(unittest.TestCase):
    def build(self, recipients, page_outputs):
        credits = [(payee(n), 1000 + n) for n in range(recipients)]
        return AuditPaymentPages(credits, sum(a for _, a in credits), page_outputs,
                                 credit_root=ROOT_OF_CREDITS, credited_slots=recipients + 3)

    def test_every_page_leads_to_the_root_for_many_shapes(self):
        for recipients, page_outputs in ((1, 1), (1, 5), (2, 1), (3, 1), (5, 2), (7, 3), (8, 2), (9, 2),
                                         (17, 4), (40, 7)):
            pages = self.build(recipients, page_outputs)
            count = -(-recipients // page_outputs)
            seen = []
            for index in range(count):
                with self.subTest(recipients=recipients, page_outputs=page_outputs, page=index):
                    if index == 0:
                        certificate = pages.for_gold(0, cutoff_golds=9, approvals=[(0, b"sig")])
                    else:
                        certificate = pages.for_gold(index)
                    rebuilt, rest = root_from_page(pages, index, certificate)
                    self.assertEqual(rebuilt, pages.root)
                    if index == 0:
                        self.assertEqual(rest, compact_bytes(1) + compact_bytes(0) + compact_bytes(3) + b"sig")
                    else:
                        self.assertEqual(rest, b"")
                    seen += certificate["payments"]
            # Every payee exactly once, the whole pot, never more than a page's outputs.
            self.assertEqual(len({p["script"] for p in seen}), recipients)
            self.assertEqual(sum(int(p["amount_atomic"]) for p in seen), pages.pot)

    def test_the_verifier_here_catches_a_changed_payment(self):
        pages = self.build(9, 2)
        certificate = pages.for_gold(2)
        certificate["payments"][1] = dict(certificate["payments"][1],
                                          amount_atomic=str(int(certificate["payments"][1]["amount_atomic"]) + 1))
        self.assertNotEqual(root_from_page(pages, 2, certificate)[0], pages.root)

    def test_the_opening_page_carries_the_signed_plan(self):
        pages = self.build(5, 2)
        tag, body = unwrap(pages.for_gold(0, cutoff_golds=77, approvals=[(1, b"a"), (4, b"bc")])["authorization"])
        self.assertEqual(tag, TAG)
        self.assertEqual(unpack_from("<Q", body, 0)[0], 77)
        recipients, at = read_compact(body, 8)
        self.assertEqual(recipients, 5)
        self.assertEqual(body[at:at + 32], pages.root)
        self.assertEqual(unpack_from("<Q", body, at + 32)[0], pages.credited_slots)
        self.assertEqual(body[at + 40:at + 72], ROOT_OF_CREDITS)
        self.assertTrue(body.endswith(compact_bytes(2) + compact_bytes(1) + b"\x01a" + compact_bytes(4) + b"\x02bc"))

    def test_signing_work_binds_the_cutoff_and_the_plan(self):
        pages = self.build(5, 2)
        self.assertNotEqual(pages.signing_work(1), pages.signing_work(2))
        self.assertNotEqual(pages.signing_work(1), self.build(6, 2).signing_work(1))
        for bad in (0, 1 << 64, -1, 1.0, None):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                pages.signing_work(bad)

    def test_approvals_belong_to_the_opening_page_only(self):
        pages = self.build(5, 2)
        refusals = [dict(page=0), dict(page=0, cutoff_golds=3), dict(page=0, approvals=[(0, b"s")]),
                    dict(page=1, cutoff_golds=3), dict(page=1, approvals=[(0, b"s")]),
                    dict(page=0, cutoff_golds=3, approvals=[(2, b"s"), (1, b"t")]),
                    dict(page=0, cutoff_golds=3, approvals=[(1, b"s"), (1, b"t")]),
                    dict(page=0, cutoff_golds=3, approvals=[(0, b"")]),
                    dict(page=0, cutoff_golds=3, approvals=[(0, "sig")]),
                    dict(page=0, cutoff_golds=0, approvals=[(0, b"s")])]
        for case in refusals:
            with self.subTest(case=case), self.assertRaises(ValueError):
                pages.for_gold(**case)

    def test_pages_outside_the_plan_are_refused(self):
        pages = self.build(5, 2)
        for page, count in ((3, 1), (-1, 1), (1, 0), (2, 2), (True, 1)):
            with self.subTest(page=page, count=count), self.assertRaises(ValueError):
                pages.for_gold(page, page_count=count)

    def test_too_many_approvals_exceed_the_native_budget(self):
        pages = self.build(3, 3)
        approvals = [(i, b"\x30" * 72) for i in range(250)]
        with self.assertRaisesRegex(ValueError, "native script budget"):
            pages.for_gold(0, cutoff_golds=1, approvals=approvals)
        self.assertLess(len(unwrap(pages.for_gold(0, cutoff_golds=1, approvals=approvals[:100])
                                   ["authorization"])[1]), MAX_AUTHORIZATION_BYTES)

    def test_a_frontier_over_all_pages_needs_no_boundary(self):
        pages = self.build(8, 2)
        certificate = pages.for_gold(0, page_count=4, cutoff_golds=1, approvals=[(0, b"s")], frontier=True)
        tag, body = unwrap(certificate["authorization"])
        self.assertEqual(tag, FRONTIER_TAG)
        _, at = read_compact(body, 8)
        at += 72
        self.assertEqual(body[at:at + 2], compact_bytes(4) + compact_bytes(0))
        self.assertEqual(len(certificate["payments"]), 8)

    def test_a_frontier_rebuilds_the_root_with_its_pages(self):
        pages = self.build(16, 2)        # 8 pages, a tree of depth 3
        for first, count in ((0, 1), (1, 2), (2, 3), (5, 3), (3, 4), (7, 1)):
            with self.subTest(first=first, count=count):
                kwargs = dict(cutoff_golds=1, approvals=[(0, b"s")]) if first == 0 else {}
                certificate = pages.for_gold(first, page_count=count, frontier=True, **kwargs)
                tag, body = unwrap(certificate["authorization"])
                self.assertEqual(tag, FRONTIER_TAG)
                at = 0
                if first == 0:
                    _, at = read_compact(body, 8)
                    at += 72
                self.assertEqual(read_compact(body, at)[0], count)
                boundary, at = read_compact(body, read_compact(body, at)[1])
                nodes = []
                for _ in range(boundary):
                    total, = unpack_from("<q", body, at)
                    nodes.append((total, body[at + 8:at + 40], body[at + 40:at + 72], body[at + 72:at + 104]))
                    at += 104
                payments = certificate["payments"]
                leaves = [leaf(first + i, 2, payments[2 * i:2 * i + 2]) for i in range(count)]
                self.assertEqual(self.fold(first, count, leaves, nodes), pages.root)

    def fold(self, first, count, leaves, boundary):
        """Walk the tree left to right: covered leaves come from the pages, the rest from the boundary."""
        boundary = list(boundary)
        leaves = list(leaves)

        def node(level, index):
            low, high = index << level, (index + 1) << level
            if high <= first or low >= first + count:
                return boundary.pop(0)
            if level == 0:
                return leaves.pop(0)
            return merge(node(level - 1, index * 2), node(level - 1, index * 2 + 1))

        top = node(3, 0)
        self.assertEqual((boundary, leaves), ([], []))
        return top[1]


if __name__ == "__main__":
    unittest.main()
