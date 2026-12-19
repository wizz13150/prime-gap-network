"""Lot 144, voie B (Alex, 19 Dec 2026): one live ticket per worker (card) of one miner identity.

State of the art: Stratum V2 opens one channel per device under one user identity; here each worker's ticket is
signed by the owner key itself and carries its worker number in the first byte of the signed generation.
Design review by Fable (GO WITH CHANGES): activation by the piece's own signed issue time, worker = low six bits
(a total function), and three checks stay per owner: one range per owner before E, retained hours, and no two
workers on one range.
"""
import os
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
from test_self_reservations import (CHAIN, NOW, OWNER_ONE, OWNER_TWO, Signer, piece,  # noqa: E402
                                    request_for)
import self_reservations as module  # noqa: E402
from gold_chain_rules import SELF_RESERVATION_RULES  # noqa: E402
from self_reservations import HOUR, HELD, SelfReservations, worker_generation, worker_of  # noqa: E402

START = NOW - 600  # the rule counts for pieces issued from here on


def gen(worker, fill="5a"):
    return f"{worker:02x}" + fill * 15


class WorkerTickets(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.count = 0
        saved = dict(module.WORKER_TICKETS_FROM)
        self.addCleanup(lambda: (module.WORKER_TICKETS_FROM.clear(), module.WORKER_TICKETS_FROM.update(saved)))
        module.WORKER_TICKETS_FROM[CHAIN] = START

    def store(self):
        self.count += 1
        path = os.path.join(self.folder.name, f"node{self.count}.sqlite")
        return SelfReservations(path, CHAIN, lambda *a: module_verify(*a), rules=SELF_RESERVATION_RULES,
                                clock=lambda: NOW)

    def test_worker_number_is_a_total_function(self):
        for byte in range(256):
            generation = f"{byte:02x}" + "11" * 15
            self.assertEqual(worker_of(CHAIN, generation, START), byte & 63)
            self.assertEqual(worker_of(CHAIN, generation, START - 1), 0)  # before the rule: worker 0
        for worker in (0, 1, 39, 63):
            self.assertEqual(worker_of(CHAIN, worker_generation(worker), START), worker)
        for wrong in (-1, 64, "1", None):
            with self.assertRaises(ValueError):
                worker_generation(wrong)

    def test_two_workers_hold_two_tickets_each_once(self):
        store = self.store()
        self.assertIs(store.receive(piece(OWNER_ONE, 1000, NOW + HOUR, gen(0)), NOW), True)
        self.assertIs(store.receive(piece(OWNER_ONE, 1001, NOW + HOUR, gen(1)), NOW), True)
        # Each worker still holds one live range only.
        self.assertIs(store.receive(piece(OWNER_ONE, 1002, NOW + HOUR, gen(1, "6b")), NOW), False)
        # Per owner: no second piece on a range before E, even from another worker.
        self.assertIs(store.receive(piece(OWNER_ONE, 1000, NOW + HOUR, gen(2)), NOW), False)
        self.assertEqual(store.own_range(OWNER_ONE, NOW, worker=0), 1000)
        self.assertEqual(store.own_range(OWNER_ONE, NOW, worker=1), 1001)
        self.assertEqual(store.held(OWNER_ONE, NOW, worker=1).range, 1001)
        self.assertIsNone(store.held(OWNER_ONE, NOW, worker=2))

    def test_before_the_rule_one_ticket_per_owner_as_before(self):
        module.WORKER_TICKETS_FROM[CHAIN] = NOW + 10 * HOUR
        store = self.store()
        self.assertIs(store.receive(piece(OWNER_ONE, 1000, NOW + HOUR, gen(0)), NOW), True)
        self.assertIs(store.receive(piece(OWNER_ONE, 1001, NOW + HOUR, gen(1)), NOW), False)

    def test_reserve_per_worker_never_touches_a_sibling(self):
        store = self.store()
        signer = Signer(OWNER_ONE)
        window = list(range(1000, 1500))
        first = store.reserve(signer, window, request_for, NOW, worker=0)
        second = store.reserve(signer, window, request_for, NOW, worker=1)
        self.assertIsNotNone(first)
        self.assertIsNotNone(second)
        self.assertNotEqual(first.range, second.range)
        self.assertEqual((first.worker, second.worker), (0, 1))
        # Each worker gets its own piece back until E; neither wiped the other.
        self.assertEqual(store.reserve(signer, window, request_for, NOW + 60, worker=0), first)
        self.assertEqual(store.reserve(signer, window, request_for, NOW + 60, worker=1), second)
        live = store.live(NOW + 60)
        self.assertEqual(live[first.range], first)
        self.assertEqual(live[second.range], second)

    def test_forty_workers_draw_forty_distinct_ranges(self):
        store = self.store()
        signer = Signer(OWNER_ONE)
        window = list(range(1000, 1500))
        pieces = [store.reserve(signer, window, request_for, NOW, worker=w) for w in range(40)]
        self.assertTrue(all(p is not None for p in pieces))
        self.assertEqual(len({p.range for p in pieces}), 40)
        self.assertEqual(sorted(p.worker for p in pieces), list(range(40)))
        # Another miner never draws a range of the farm.
        other = store.reserve(Signer(OWNER_TWO), window, request_for, NOW)
        self.assertNotIn(other.range, {p.range for p in pieces})

    def test_a_door_keeps_one_ticket_for_an_owner_without_proven_work(self):
        store = self.store()
        first = piece(OWNER_TWO, 1000, NOW + HOUR, gen(0))
        self.assertIs(store.serve(first, NOW, open_ranges=None, strangers=20), True)
        self.assertEqual(store.serve(piece(OWNER_TWO, 1001, NOW + HOUR, gen(1)), NOW, open_ranges=None,
                                     strangers=20), HELD)
        self.assertIs(store.serve(piece(OWNER_TWO, 1001, NOW + HOUR, gen(1)), NOW, open_ranges=None,
                                  strangers=20, proven=True), True)


def module_verify(actor, signature, challenge):
    from test_self_reservations import fake_verify
    return fake_verify(actor, signature, challenge)


if __name__ == "__main__":
    unittest.main(verbosity=2)
