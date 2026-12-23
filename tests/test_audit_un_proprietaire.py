"""One door hands out each audit place (rendezvous hashing, Thaler and Ravishankar 1996).

Bench 52 (21 Dec 2026): every node offered every audit place, so a node told a miner to wait 3 s for the takes that
might cross its own. Every node now computes, alike, which door hands out each place from the doors it hears
(node_load): only that door offers it, and a take there waits for nobody. A place its owner leaves free (no free
miner there, a node gone) is offered by every door after OWNER_FALLBACK_SECONDS, and starts on the owner's yes. The draw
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
            node.service.gateway.node_loads = SimpleNamespace(doors=lambda: list(doors), me=lambda me=me: me,
                                                                 heard=lambda door: 0)
        self.assertFalse(self.places(self.left) | self.places(self.right), "no owner is sure yet: nothing offered")
        self.settle()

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

    def test_the_first_miner_that_asks_late_leaves_with_the_audit(self):
        """Bench zero-doublon62 (21 Dec 2026): the clock of the fallback started at the first miner that asked, who
        left for a ticket with nothing; an audit nobody computed waited up to 144 s."""
        self.now += ar.OWNER_FALLBACK_SECONDS
        self.assertEqual(self.places(self.right), self.places(self.left), "every place, at the first request")

    def test_the_report_known_longest_is_offered_first(self):
        """Bench zero-doublon69 (22 Dec 2026): a second audit waited up to 13 min while cards took newer reports."""
        self.now += ar.OWNER_FALLBACK_SECONDS
        rounds = self.left.service.autonomous
        order = lambda: [o["deposit"] for o in rounds.offers(m.A, rounds.head, 3)]  # noqa: E731
        before = order()
        self.assertGreater(len(before), 1)
        with rounds.lock:
            last = next(job for job, _, _ in rounds.prior.values() if job.placed.deposit.script().hex() == before[-1])
            for slot in (0, 1):
                rounds.offerable[rounds._place(last, slot)] -= 60
        self.assertEqual(order()[0], before[-1])

    def test_a_report_first_met_in_a_block_keeps_its_turn_too(self):
        """Fable, 22 Dec 2026: without its own arrival it came behind every newer report, at each request."""
        rounds = self.left.service.autonomous
        with rounds.lock:
            job, draw, _ = next(iter(rounds.prior.values()))
            rounds.offerable = {}
            with patch.object(rounds, "prior", {}), patch.object(rounds, "jobs", {"in a block": (job, draw)}):
                rounds._note_arrivals()
            self.assertEqual(set(rounds.offerable), {rounds._place(job, slot) for slot in (0, 1)})

    def settle(self):
        """Both doors have known each other for longer than a change of owner takes, and the reports arrive now."""
        for node in (self.left, self.right):
            with node.service.autonomous.lock:
                node.service.autonomous._owner_view()
        self.now += ar.LISTEN_SECONDS + 1
        for node in (self.left, self.right):
            rounds = node.service.autonomous
            with rounds.lock:
                rounds.offerable = {}
                getattr(rounds, "_note_arrivals", lambda: None)()

    def test_a_take_on_an_owned_place_waits_for_nobody(self):
        self.settle()
        waits = []
        self.waited = lambda: waits.append(1)
        first = self.left.miner(m.A)
        mine = self.takes(first, self.left)[0]
        self.assertTrue(first.autonomous.tell_taken(first, None, (mine,), int(ar.time.time())))
        self.assertEqual(waits, [], "its door owns the place: it decides at once")

    def test_a_new_owner_decides_nothing_before_the_others_know_it(self):
        first = self.left.miner(m.A)
        mine = self.takes(first, self.left)[0]
        rounds = self.left.service.autonomous
        rounds.views[:] = [((("owner-right", "b"),), self.now), (rounds.views[-1][0], None)]
        self.assertFalse(first.autonomous.tell_taken(first, None, (mine,), int(ar.time.time())))

    def test_a_take_on_another_doors_place_needs_its_yes(self):
        """Offered after the fallback, never computed on silence: only the owner's yes starts it."""
        self.settle()
        # Every place belongs to the left door, which never hears this take.
        self.enterContext(patch.object(type(self.right.service.autonomous), "_owner_of",
                                       staticmethod(lambda doors, place: ("owner-left", "a"))))
        self.assertFalse(self.places(self.right))
        self.now += ar.OWNER_FALLBACK_SECONDS
        second = self.right.miner(m.B)
        theirs = self.takes(second, self.right)
        self.assertTrue(theirs, "a place of the left door, offered on the right after the fallback")
        waits = []
        self.waited = lambda: waits.append(1)
        self.assertFalse(second.autonomous.tell_taken(second, None, theirs[:1], int(ar.time.time())), "silence is no yes")
        self.assertEqual(len(waits), ar.GRANT_STEPS)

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
