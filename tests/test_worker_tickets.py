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
from self_reservations import AHEAD_WORKERS, FULL, HOUR, HELD, SelfReservations, worker_generation, worker_of  # noqa: E402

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
        # Per owner: no second piece on a range before E, even from another worker. Two cards drawing one range at
        # two doors at once is not an offence: not kept, and no strike for the relay (Fable audit, finding 8).
        self.assertIs(store.receive(piece(OWNER_ONE, 1000, NOW + HOUR, gen(2)), NOW), module.STALE)
        self.assertEqual(store.own_range(OWNER_ONE, NOW, worker=0), 1000)
        self.assertEqual(store.own_range(OWNER_ONE, NOW, worker=1), 1001)
        self.assertEqual(store.held(OWNER_ONE, NOW, worker=1).range, 1001)
        self.assertIsNone(store.held(OWNER_ONE, NOW, worker=2))

    def test_a_card_above_zero_waits_for_the_rule(self):
        # Fable audit of voie B, finding 1: before the rule's time, a second card's piece would count as worker 0
        # and replace the attached card's ticket. Nothing above worker 0 is reserved before it.
        module.WORKER_TICKETS_FROM[CHAIN] = NOW + 10 * HOUR
        store = self.store()
        signer = Signer(OWNER_ONE)
        window = list(range(1000, 1500))
        first = store.reserve(signer, window, request_for, NOW)
        with self.assertRaises(ValueError):
            store.reserve(signer, window, request_for, NOW + 5, worker=3)
        self.assertEqual(sorted(store.live(NOW + 10)), [first.range])
        self.assertEqual(store.held(OWNER_ONE, NOW + 10).range, first.range)
        module.WORKER_TICKETS_FROM.pop(CHAIN)
        with self.assertRaises(ValueError):
            store.reserve(signer, window, request_for, NOW + 5, worker=1)
        self.assertFalse(module.workers_active(CHAIN, NOW))

    def test_a_withdrawn_range_never_goes_to_a_sibling(self):
        # Fable audit of voie B, finding 2: worker 0 withdrew a range and moved on; the range reopens and worker 1
        # draws it. Worker 0's signed hour is never handed to worker 1, and worker 0 keeps its live ticket.
        store = self.store()
        signer = Signer(OWNER_ONE)
        window = list(range(1000, 1500))
        first = store.reserve(signer, window, request_for, NOW, worker=0)
        then = store.reserve(signer, [n for n in window if n != first.range], request_for, NOW + 10, worker=0)
        self.assertNotEqual(then.range, first.range)
        self.assertIsNone(store.reserve(signer, [first.range], request_for, NOW + 20, worker=1))
        self.assertEqual(store.held(OWNER_ONE, NOW + 21, worker=0).range, then.range)
        self.assertIsNone(store.held(OWNER_ONE, NOW + 21, worker=1))

    def test_an_unproven_miner_with_a_closed_ticket_takes_its_next_one(self):
        # Fable audit of voie B, finding 3: a pre-144 miner signs a random first byte, so its next piece can carry
        # another worker number. Once its first range left the window (claimed in a block), the next piece is
        # kept, never HELD for the rest of the first hour. So is another card's while the first one is live.
        store = self.store()
        self.assertIs(store.serve(piece(OWNER_ONE, 38, NOW + HOUR, gen(5)), NOW, open_ranges={38, 39},
                                  strangers=5), True)
        self.assertIs(store.serve(piece(OWNER_ONE, 39, NOW + HOUR, gen(9)), NOW, open_ranges={39},
                                  strangers=5), True)
        other = self.store()
        self.assertIs(other.serve(piece(OWNER_TWO, 40, NOW + HOUR, gen(5)), NOW, open_ranges={40, 41},
                                  strangers=5), True)
        self.assertIs(other.serve(piece(OWNER_TWO, 41, NOW + HOUR, gen(9)), NOW, open_ranges={40, 41},
                                  strangers=5), True)

    def test_a_card_never_asks_a_range_its_siblings_computed(self):
        # Fable audit of voie B, finding 9: a door without a sibling's report yet must not offer its range again.
        from pathlib import Path
        from light_work_client import LightReservations
        root = Path(self.folder.name) / "identity"
        zero = LightReservations(root / "outbox", CHAIN, OWNER_ONE, 0, root)
        three = LightReservations(root / "worker-3" / "outbox", CHAIN, OWNER_ONE, 3, root)
        later = NOW + 10 * HOUR
        for tickets, number in ((zero, "1000"), (three, "1001")):
            tickets.done, tickets.done_until = [number], {number: later}
            tickets._save()
        self.assertEqual(zero.exclusions(NOW), ["1000", "1001"])
        self.assertEqual(three.exclusions(NOW), ["1001", "1000"])
        alone = LightReservations(root / "outbox", CHAIN, OWNER_ONE, 0)  # no identity folder given: as before
        self.assertEqual(alone.exclusions(NOW), ["1000"])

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

    def test_a_door_keeps_one_ticket_per_card_of_a_miner_without_a_gold(self):
        # Bench zero-doublon62 (21 Dec 2026): the second card waited for the end of the first one's ticket.
        store = self.store()
        first = piece(OWNER_TWO, 1000, NOW + HOUR, gen(0))
        self.assertIs(store.serve(first, NOW, open_ranges=None, strangers=20), True)
        self.assertIs(store.serve(piece(OWNER_TWO, 1001, NOW + HOUR, gen(1)), NOW, open_ranges=None,
                                  strangers=20), True)
        self.assertEqual(store.serve(piece(OWNER_TWO, 1002, NOW + HOUR, gen(1)), NOW, open_ranges=None,
                                     strangers=20), HELD, "one ticket per card")

    def test_a_door_counts_the_cards_of_miners_without_a_gold_not_their_tickets(self):
        # Every card reserves its next ticket as the present one starts (Alex, 23 Dec 2026): counted by ticket, ten such
        # cards would fill the 20 places and shut the door on the eleventh, which has nothing at all.
        store, numbers = self.store(), iter(range(1000, 1100))
        serve = lambda owner, worker: store.serve(  # noqa: E731
            piece(owner, next(numbers), NOW + HOUR, gen(worker)), NOW, open_ranges=None, strangers=20)
        miners = ["0014" + f"{index:040x}" for index in range(1, 22)]
        for owner in miners[:20]:
            self.assertIs(serve(owner, 0), True)
        for owner in miners[:20]:
            self.assertIs(serve(owner, AHEAD_WORKERS), True, "a full door still gives a card its next ticket")
        self.assertEqual(store.strangers(NOW), 20)
        self.assertEqual(serve(miners[20], 0), FULL)
        self.assertEqual(serve(miners[0], 1), FULL, "another card is another place")

    def test_the_card_number_is_signed_with_the_ticket_request(self):
        from ticket_intent import early_ticket_challenge, worker_ticket_challenge
        plan, head = "c3" * 32, "d4" * 32
        # Worker 0 signs exactly what every existing miner signs.
        self.assertEqual(worker_ticket_challenge(CHAIN, plan, head, OWNER_ONE, 0),
                         early_ticket_challenge(CHAIN, plan, 0, head, OWNER_ONE))
        challenges = {worker_ticket_challenge(CHAIN, plan, head, OWNER_ONE, w) for w in range(64)}
        self.assertEqual(len(challenges), 64)  # a request cannot be replayed for another card
        with self.assertRaises(ValueError):
            worker_ticket_challenge(CHAIN, plan, head, OWNER_ONE, 64)

    def test_each_card_keeps_its_own_ticket_file(self):
        from light_work_client import LightReservations
        from pathlib import Path
        folder = Path(self.folder.name)
        zero, five = LightReservations(folder, CHAIN, OWNER_ONE), LightReservations(folder, CHAIN, OWNER_ONE, 5)
        self.assertEqual(zero.path.name, "light-reservations.json")
        self.assertEqual(five.path.name, "light-reservations-w5.json")
        self.assertEqual((zero.worker, five.worker), (0, 5))

    def test_horizon_and_the_engine_activate_at_the_same_time(self):
        import re
        from pathlib import Path
        import ast
        source = (Path(__file__).resolve().parents[1] / "src" / "engine" / "gold" / "self_reservations.py").read_text("utf-8")
        # The shipped table, read from the source (other tests of this file add entries to the imported one).
        WORKER_TICKETS_FROM = next(ast.literal_eval(node.value) for node in ast.parse(source).body
                                   if isinstance(node, ast.Assign) and getattr(node.targets[0], "id", "") == "WORKER_TICKETS_FROM")
        header = (Path(__file__).resolve().parents[1] / "src" / "app" / "horizon_card_workers.h").read_text("utf-8")
        table = header.split("workerTicketsActivations[] = {", 1)[1].split("};", 1)[0]
        app = {genesis.lower(): int(issued) for genesis, issued in re.findall(r'\{"([0-9a-fA-F]*)",\s*([0-9]+)\}', table)
               if int(issued) > 0}
        self.assertEqual(app, {genesis.lower(): int(issued) for genesis, issued in WORKER_TICKETS_FROM.items()})


def module_verify(actor, signature, challenge):
    from test_self_reservations import fake_verify
    return fake_verify(actor, signature, challenge)


if __name__ == "__main__":
    unittest.main(verbosity=2)
