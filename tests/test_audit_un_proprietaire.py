"""One door hands out each audit place (rendezvous hashing, Thaler and Ravishankar 1996).

Bench 52 (21 Dec 2026): every node offered every audit place, so a node told a miner to wait 3 s for the takes that
might cross its own. Every node now computes, alike, which door hands out each place from the doors it hears
(node_load): only that door offers it, and a take there waits for nobody. A place its owner leaves free (no free
miner there, a node gone) is offered by every door after OWNER_FALLBACK_SECONDS, and then waits as before. The draw
stays random and every miner can audit every miner: only who hands the place out is fixed.
"""

from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double as once

m, ar = once.m, once.ar


class OneDoorPerPlace(once.OneSearchPerAudit):

    def setUp(self):
        super().setUp()
        doors = [("owner-left", "a"), ("owner-right", "b")]
        for node, me in ((self.left, doors[0]), (self.right, doors[1])):
            node.service.gateway.node_loads = SimpleNamespace(doors=lambda: list(doors), me=lambda me=me: me)

    def places(self, node, actor=m.A):
        """Every place this door offers that miner now (a miner is handed two at a time: here, all of them)."""
        rounds = node.service.autonomous
        every = lambda remaining, limit: [(s, slots) for s, slots in remaining.items() if slots]  # noqa: E731
        with patch.object(ar, "select_slots", every):
            return {(o["deposit"], o["position"], slot) for o in rounds.offers(actor, rounds.head)
                    for slot in o["slots"]}

    def test_each_place_is_offered_by_one_door(self):
        left, right = self.places(self.left), self.places(self.right)
        self.assertTrue(left and right, "both doors own places")
        self.assertFalse(left & right, "no place is offered by two doors")

    def test_a_place_left_free_is_offered_by_every_door_after_the_fallback(self):
        left, right = self.places(self.left), self.places(self.right)
        self.now += ar.OWNER_FALLBACK_SECONDS - 1
        self.assertEqual(self.places(self.right), right, "not before")
        self.now += 1
        self.assertEqual(self.places(self.right), left | right)

    def test_a_take_on_an_owned_place_waits_for_nobody(self):
        waits = []
        self.waited = lambda: waits.append(1)
        first = self.left.miner(m.A)
        mine = self.takes(first, self.left)[0]
        self.assertTrue(first.autonomous.tell_taken(first, None, (mine,), int(ar.time.time())))
        self.assertEqual(waits, [], "its door owns the place: no take of another door can cross it")

    def test_a_take_on_a_place_offered_after_the_fallback_waits_as_before(self):
        self.places(self.right)
        self.now += ar.OWNER_FALLBACK_SECONDS
        waits = []
        self.waited = lambda: waits.append(1)
        second = self.right.miner(m.B)
        owned = self.places(self.left)
        theirs = [t for t in self.takes(second, self.right)
                  if (t.job.placed.deposit.script().hex(), t.job.placed.position, t.slot) in owned]
        self.assertTrue(theirs, "a place of the left door, offered on the right after the fallback")
        self.assertTrue(second.autonomous.tell_taken(second, None, theirs[:1], int(ar.time.time())))
        self.assertEqual(len(waits), ar.HEAD_WAIT_STEPS, "another door may have handed it out: it waits")

    def test_without_the_doors_every_door_offers_every_place(self):
        for node in (self.left, self.right):
            del node.service.gateway.node_loads
        self.assertEqual(self.places(self.left), self.places(self.right))


def load_tests(loader, tests, pattern):
    return loader.loadTestsFromNames(
        [f"{OneDoorPerPlace.__name__}.{name}" for name in vars(OneDoorPerPlace) if name.startswith("test_")],
        sys.modules[__name__])


if __name__ == "__main__":
    unittest.main()
