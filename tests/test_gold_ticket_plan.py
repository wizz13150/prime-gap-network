"""Gold ticket plans are decoded strictly and their successors stay continuous.

gold_ticket_plan.GoldTicketPlan reads the signer plan Core publishes and derives the next
one. These tests check the round trip, every malformed encoding (lengths, order, limits,
overflow), the successor rules, and what the renewal hash and the approval bind.
(Code audit I13: gold_ticket_plan had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_gold_ticket_plan.py
"""
import os
from pathlib import Path
import struct
import sys
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from gold_ticket_plan import MAX_ACTOR_SCRIPT_BYTES, PLAN_HEADER, GoldTicketPlan, read_compact  # noqa: E402

A = "0014" + "aa" * 20
B = "0014" + "bb" * 20
C = "0014" + "cc" * 20


def raw_plan(first=1000, rounds=4, last=50, actors=(A, B), count=None):
    body = PLAN_HEADER.pack(first, rounds, last) + bytes([len(actors) if count is None else count])
    for actor in actors:
        script = bytes.fromhex(actor)
        body += bytes([len(script)]) + script
    return body


class Compact(unittest.TestCase):
    def test_canonical_sizes(self):
        self.assertEqual(read_compact(b"\xfc", 0), (252, 1))
        self.assertEqual(read_compact(b"\xfd\xfd\x00", 0), (253, 3))
        self.assertEqual(read_compact(b"\xfe\x00\x00\x01\x00", 0), (65536, 5))
        self.assertEqual(read_compact(b"\xff" + (1 << 32).to_bytes(8, "little"), 0), (1 << 32, 9))

    def test_noncanonical_or_truncated(self):
        for raw in (b"", b"\xfd\xfc\x00", b"\xfd\x00", b"\xfe\xff\xff\x00\x00", b"\xff\x01\x00\x00\x00\x00\x00\x00\x00",
                    b"\xfe\x00"):
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                read_compact(raw, 0)


class Decode(unittest.TestCase):
    def test_round_trip(self):
        plan = GoldTicketPlan.from_hex(raw_plan().hex())
        self.assertEqual(plan, GoldTicketPlan(1000, 4, 50, (A, B)))
        self.assertEqual(plan.encode(), raw_plan())

    def test_refusals(self):
        cases = {"empty": "", "header only": PLAN_HEADER.pack(1, 1, 1).hex(), "upper case": raw_plan().hex().upper(),
                 "no rounds": raw_plan(rounds=0).hex(), "no deadline": raw_plan(last=0).hex(),
                 "negative deadline": raw_plan(last=-5).hex(), "no actors": raw_plan(actors=()).hex(),
                 "unsorted": raw_plan(actors=(B, A)).hex(), "duplicate": raw_plan(actors=(A, A)).hex(),
                 "count too high": raw_plan(count=3).hex(), "count too low": raw_plan(count=1).hex(),
                 "trailing byte": (raw_plan() + b"\x00").hex(), "truncated": raw_plan().hex()[:-2],
                 "empty actor": (PLAN_HEADER.pack(1, 1, 1) + b"\x01\x00").hex(),
                 "range overflow": raw_plan(first=2**64 - 8, rounds=4).hex(),
                 "too long": "00" * 65537, "not text": 5}
        for name, text in cases.items():
            with self.subTest(case=name), self.assertRaises((ValueError, TypeError)):
                GoldTicketPlan.from_hex(text)

    def test_actor_script_limit(self):
        big = "51" * MAX_ACTOR_SCRIPT_BYTES
        body = PLAN_HEADER.pack(1, 1, 1) + b"\x01" + b"\xfd" + struct.pack("<H", MAX_ACTOR_SCRIPT_BYTES) + bytes.fromhex(big)
        self.assertEqual(GoldTicketPlan.from_hex(body.hex()).actors, (big,))
        body = PLAN_HEADER.pack(1, 1, 1) + b"\x01" + b"\xfd" + struct.pack("<H", 513) + b"\x51" * 513
        with self.assertRaises(ValueError):
            GoldTicketPlan.from_hex(body.hex())


class Successor(unittest.TestCase):
    PLAN = GoldTicketPlan(1000, 4, 50, (A, B))

    def test_continuous_ranges(self):
        following = self.PLAN.successor(60)
        self.assertEqual((following.first_range, following.rounds, following.actors), (1008, 4, (A, B)))
        self.assertEqual(following.last_report_height, 61)
        self.assertEqual(self.PLAN.successor(10).last_report_height, 50)

    def test_new_signers(self):
        self.assertEqual(self.PLAN.successor(60, actors=[A, B, C]).actors, (A, B, C))
        for actors in ([], [B, A], [A, A]):
            with self.subTest(actors=actors), self.assertRaises(ValueError):
                self.PLAN.successor(60, actors=actors)

    def test_carrier_height(self):
        for height in (0, -1, 2**31 - 1, 1.0, True and "1"):
            with self.subTest(height=height), self.assertRaises(ValueError):
                self.PLAN.successor(height)

    def test_no_room_left(self):
        # Two signers and four rounds use 8 ranges: the last successor ends exactly below 2**64.
        self.assertEqual(GoldTicketPlan(2**64 - 17, 4, 50, (A, B)).successor(60).first_range, 2**64 - 9)
        with self.assertRaises(ValueError):
            GoldTicketPlan(2**64 - 16, 4, 50, (A, B)).successor(60)


class Binding(unittest.TestCase):
    PLAN = GoldTicketPlan(1000, 4, 50, (A, B))
    G, PREVIOUS, PARENT = "11" * 32, "22" * 32, "33" * 32

    def test_the_renewal_hash_ignores_only_the_window_start(self):
        base = self.PLAN.authority_hash()
        self.assertEqual(GoldTicketPlan(9999, 4, 50, (A, B)).authority_hash(), base)
        for other in (GoldTicketPlan(1000, 5, 50, (A, B)), GoldTicketPlan(1000, 4, 51, (A, B)),
                      GoldTicketPlan(1000, 4, 50, (A, C))):
            with self.subTest(other=other):
                self.assertNotEqual(other.authority_hash(), base)

    def test_the_approval_binds_plan_previous_parent_and_signer(self):
        commitment, challenge = self.PLAN.approval(self.G, self.PREVIOUS, self.PARENT, A)
        self.assertEqual(len(commitment), 32)
        variants = (self.PLAN.successor(60).approval(self.G, self.PREVIOUS, self.PARENT, A),
                    self.PLAN.approval(self.G, "44" * 32, self.PARENT, A),
                    self.PLAN.approval(self.G, self.PREVIOUS, "44" * 32, A),
                    self.PLAN.approval(self.G, self.PREVIOUS, self.PARENT, B))
        for variant in variants:
            self.assertNotEqual(variant[1], challenge)
        with self.assertRaises(ValueError):
            self.PLAN.approval(self.G, self.PREVIOUS, self.PARENT, "not a script")


if __name__ == "__main__":
    unittest.main(verbosity=1)
