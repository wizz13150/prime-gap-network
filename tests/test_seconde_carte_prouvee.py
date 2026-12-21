"""Voie B: the second card of an owner with a recent Gold gets its own ticket (bench zero-doublon41, 20 Dec 2026).

After the rule started at 15:20:10, the second cards of E02 and E05 were refused "held" at 15:20:17, 15:21:28 and
15:22:25 and never computed a ticket. Two causes, both here:
1. the door asked its Core about proven work only when the quota refused the owner (FULL), never when the one live
   ticket per door of an owner without proven work held it (HELD);
2. each card keeps its own reservations file: a card that never won showed no proven work for its owner.
Since bench zero-doublon62 (21 Dec 2026) a card needs no Gold of its miner for its own ticket: held to one ticket, the
two cards of a new miner took turns.
"""
from pathlib import Path
import tempfile
import unittest

import test_light_door as t  # sets the engine path
import self_reservations  # noqa: E402
from light_work_client import LightReservations  # noqa: E402


class Door(t.DoorCase):
    def setUp(self):
        super().setUp()
        saved = dict(self_reservations.WORKER_TICKETS_FROM)
        self.addCleanup(lambda: (self_reservations.WORKER_TICKETS_FROM.clear(),
                                 self_reservations.WORKER_TICKETS_FROM.update(saved)))
        self_reservations.WORKER_TICKETS_FROM[t.CHAIN] = 1

    def two_cards(self, door, **proof):
        first = t.signed(t.MINER, self.offer(door, **proof)["offer"], generation="40" * 16)
        self.assertTrue(self.deposit(door, first, **proof)["reservation"]["kept"])
        offer = self.offer(door, done=[str(first.range)], worker=1, **proof)["offer"]
        second = t.signed(t.MINER, offer, generation="41" * 16)
        self.assertNotEqual(second.range, first.range)
        return self.deposit(door, second, **proof)["reservation"]

    def test_an_owner_with_a_recent_gold_keeps_one_ticket_per_card(self):
        door, _, _ = self.node("door", strangers=20)
        door.golds[77] = (t.MINER, 12)  # its Gold, 12 blocks deep on this branch
        kept = self.two_cards(door, proven_range="77")
        self.assertTrue(kept["kept"], kept)

    def test_the_cards_of_a_miner_without_a_gold_have_one_ticket_each(self):
        door, _, _ = self.node("door", strangers=20)
        self.assertTrue(self.two_cards(door)["kept"])

    def test_a_gold_of_another_owner_proves_nothing(self):
        door, _, _ = self.node("door", strangers=20)
        door.golds[77] = (t.OTHER if hasattr(t, "OTHER") else "0014" + "77" * 20, 12)
        self.assertTrue(self.two_cards(door, proven_range="77")["kept"])


class Cards(unittest.TestCase):
    def test_a_card_that_never_won_shows_the_gold_of_its_identity(self):
        root = Path(tempfile.mkdtemp())
        first = LightReservations(root / "light", t.CHAIN, t.MINER, 0, root)
        (root / "light").mkdir()
        first.gold = "77"
        first._save()
        (root / "worker-1" / "light").mkdir(parents=True)
        second = LightReservations(root / "worker-1" / "light", t.CHAIN, t.MINER, 1, root)
        self.assertIsNone(second.gold)
        self.assertEqual(second.proven_gold(), "77")
        stranger = LightReservations(root / "worker-1" / "light", t.CHAIN, "0014" + "33" * 20, 1, root)
        self.assertIsNone(stranger.proven_gold(), "another identity's file proves nothing")

    def test_an_old_gold_of_this_card_does_not_hide_a_recent_one_of_its_sibling(self):
        """Astra (20 Dec, 16:16): the card showed its own old Gold only, the door refused it, the sibling's was unseen."""
        root = Path(tempfile.mkdtemp())
        (root / "light").mkdir()
        first = LightReservations(root / "light", t.CHAIN, t.MINER, 0, root)
        first.gold = "77"
        first._save()
        (root / "worker-1" / "light").mkdir(parents=True)
        second = LightReservations(root / "worker-1" / "light", t.CHAIN, t.MINER, 1, root)
        second.gold = "12"
        self.assertEqual(second.proven_golds(), ["12", "77"])


if __name__ == "__main__":
    unittest.main()
