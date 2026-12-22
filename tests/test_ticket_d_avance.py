"""A card reserves its next ticket while it computes the present one (Alex, 23 Dec 2026: « si au tout début on réserve
le ticket suivant, toute attente sera complètement invisible »).

A node keeps one live ticket per worker number (voie B). A card has two numbers, its own and the one 32 above, and its
rounds alternate between them. Nothing changes for the nodes: these tests ask the real door over HTTP."""
import tempfile
import unittest
from unittest import mock

import test_light_miner_door_client as base  # sets the engine path
import self_reservations  # noqa: E402
import test_pause_entre_deux_tickets as pause  # noqa: E402
from light_work_client import AHEAD_WORKERS  # noqa: E402


class NextTicket(base.ClientCase):
    def setUp(self):
        super().setUp()
        patched = mock.patch.dict(self_reservations.WORKER_TICKETS_FROM, {base.CHAIN: 1})
        patched.start()
        self.addCleanup(patched.stop)

    def test_the_next_ticket_is_reserved_before_the_report_of_the_present_one(self):
        door = self.door()
        client = self.client(door)
        _, present = self.ticket(client, 0)
        _, following = self.ticket(client, 1)
        self.assertNotEqual(following["request_id"], present["request_id"])
        self.assertNotEqual(following["range"], present["range"])
        live = door.self_reservations.store.live(base.NOW)
        self.assertEqual(sorted(piece.worker for piece in live.values()), [0, AHEAD_WORKERS])
        # Asked again, each round keeps its own ticket and its own hour: nothing more is signed.
        self.assertEqual(self.ticket(client, 0)[1]["assigned_ticket"], present["assigned_ticket"])
        self.assertEqual(self.ticket(client, 1)[1]["assigned_ticket"], following["assigned_ticket"])
        self.assertEqual(len(self.signed), 2)

    def test_never_more_than_two_tickets_for_a_card(self):
        door = self.door()
        client = self.client(door)
        _, first = self.ticket(client, 0)
        self.ticket(client, 1)
        _, third = self.ticket(client, 2)  # the report of round 0 has not left: its ticket is still the one held
        self.assertEqual(third["assigned_ticket"], first["assigned_ticket"])
        base.door_base.DoorCase.report(door, base.MINER, int(first["range"]))
        for tickets in client._door_stores.values():
            tickets.reported(first["request_id"])
        _, third = self.ticket(client, 2)
        self.assertNotEqual(third["range"], first["range"])
        self.assertEqual(len(door.self_reservations.store.live(base.NOW)), 2)

    def test_both_tickets_come_back_after_a_restart(self):
        door = self.door()
        before = self.client(door)
        tickets = [self.ticket(before, number)[1]["assigned_ticket"] for number in (0, 1)]
        after = self.client(door)
        self.assertEqual([self.ticket(after, number)[1]["assigned_ticket"] for number in (0, 1)], tickets)
        self.assertEqual(len(self.signed), 2)

    def test_two_cards_hold_four_different_tickets(self):
        door = self.door()
        ranges = []
        for card in (0, 1):
            client = self.client(door)
            client.worker, client.card_root = card, self.folder / "miner"
            state = self.folder / "miner" / (f"worker-{card}" if card else "") / "light" / "work-request-rounds"
            with mock.patch.object(self, "state", lambda state=state: state):
                ranges += [self.ticket(client, number)[1]["range"] for number in (0, 1)]
        self.assertEqual(len(set(ranges)), 4)

    def test_a_card_whose_second_number_is_another_card_keeps_one_ticket(self):
        door = self.door()
        client = self.client(door)
        client.card_root = self.folder / "miner"
        (client.card_root / f"worker-{AHEAD_WORKERS}").mkdir(parents=True)
        _, present = self.ticket(client, 0)
        self.assertEqual(self.ticket(client, 1)[1]["assigned_ticket"], present["assigned_ticket"])

    def test_before_the_rule_of_the_tickets_per_card_one_ticket_at_a_time(self):
        self_reservations.WORKER_TICKETS_FROM.pop(base.CHAIN)
        door = self.door()
        client = self.client(door)
        _, present = self.ticket(client, 0)
        self.assertEqual(self.ticket(client, 1)[1]["assigned_ticket"], present["assigned_ticket"])


class TwoNumbers(pause.Node):
    """One live ticket per worker number, as the nodes keep it (self_reservations)."""

    def __init__(self):
        super().__init__()
        self.slots = {}

    def observe(self, anchor, script, number, **ignored):
        with self.lock:
            held = self.slots.get(number & 1)
            if held is None or held in self.staged:
                self.number += 1
                held = self.slots[number & 1] = f"{self.number:064x}"
                self.drawn[held] = pause.monotonic()
            return pause.HEAD, {"ticket": held, "number": int(held, 16)}


class TheCardNeverWaits(unittest.TestCase):
    """The real ticket loop. The node answers after ANSWER seconds, a relay look takes 1.5 s, a report 3 s to stage."""
    ANSWER = 2.0

    def run_miner(self, stage_seconds=3.0):
        with tempfile.TemporaryDirectory() as folder:
            def stage(ticket):
                pause.sleep(stage_seconds)
                miner.node.stage(ticket)
            miner = pause.Miner(folder, stage=stage)
            miner.node = TwoNumbers()

            def slow(*args, **options):
                pause.sleep(self.ANSWER)
                return miner.node.observe(*args, **options)
            miner.miner.client.observe_planned_work = slow
            miner.miner.client.ticket_worker = lambda number: AHEAD_WORKERS * (number & 1)
            return miner.run()

    def test_a_slow_node_and_a_slow_report_never_stop_the_card(self):
        miner = self.run_miner()
        idle = miner.at("search 1") - miner.at("end 0")
        print(f"\nGPU idle between two tickets: {idle:.2f} s")
        self.assertLess(idle, 0.5)
        self.assertEqual([name for name, _ in miner.events if name.startswith("replay")], [])

    def test_the_next_ticket_is_asked_as_the_present_one_starts(self):
        miner = self.run_miner()
        second = miner.node.drawn[f"{1:064x}"]
        self.assertLess(second - miner.at("search 0"), self.ANSWER + 1)

    def test_never_two_tickets_ahead(self):
        """Alex, 16 Dec 2026: one ticket reserved before the end of the present one, not two."""
        self.assertLessEqual(len(self.run_miner().node.drawn), 3)  # the one done, the one begun and the next


if __name__ == "__main__":
    unittest.main()
