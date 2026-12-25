"""Two computers of one identity ask for the same audit in the same second (Astra, report 7, 24 Dec 2026).

A search is its miner and its second: the node took the two for one search asked twice, said yes to both, and the audit
was computed twice. The cards of one computer are told apart by their shared folder; two computers share none. Each
draws its seconds, and a node says when it held that search already: a computer that never asked knows it is another's."""
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double as once

m, ar = once.m, once.ar


class TwoComputers(once.OneSearchPerAudit):
    def computer(self, node, place, seconds=0.4, meanwhile=lambda: None):
        """The first card of a computer of A: each computer has its own folder, its card the place it reserved."""
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        worker = self.auditor(node, m.A, seconds, meanwhile)
        worker.client.card_root, worker.client.worker = folder.name, 0
        worker.client._places = SimpleNamespace(place=place)
        return worker

    def same_second(self, first_door, second_door, places=(0, 1)):
        done = []
        first = self.computer(first_door, places[0], meanwhile=lambda: done or done.append(second.compute(theirs)))
        second = self.computer(second_door, places[1])
        mine, theirs = self.takes(first, first_door)[0], self.takes(second, second_door)[0]
        self.assertEqual(once.key(mine), once.key(theirs))
        began = int(ar.time.time())
        self.assertTrue(first.compute(mine))
        self.assertEqual(done, [False], "the second computer goes to other work")
        self.assertEqual(int(ar.time.time()), began, "all in one second")
        self.assertEqual(self.searched[once.key(mine)], 1, "computed by both computers")

    def test_at_one_node(self):
        self.same_second(self.left, self.left)

    def test_at_two_nodes(self):
        self.same_second(self.left, self.right)

    def test_two_known_places_never_name_the_same_second(self):
        """Whatever the second, and never far from the clock nor ahead of it."""
        cards = [self.computer(self.left, place) for place in range(4)]
        for second in range(1_800_000_000, 1_800_000_200):
            named = [ar._own_second(card, second) for card in cards]
            self.assertEqual(len(set(named)), 4)
            self.assertTrue(all(0 <= second - one < 32 for one in named))

    def test_no_two_computers_share_their_seconds_for_good(self):
        """Their places not known, one pair of computers in four named the same second each time (review of 25 Dec)."""
        cards = [self.computer(self.left, None) for _ in range(12)]
        seconds = range(1_800_000_000, 1_800_000_200)
        named = [[ar._own_second(card, second) for second in seconds] for card in cards]
        for n, one in enumerate(named):
            for other in named[:n]:
                self.assertLess(sum(map(int.__eq__, one, other)), 40, "of 200, 6 expected")
        self.assertTrue(all(0 <= second - one < 32 for card in named for second, one in zip(seconds, card)))

    def test_a_second_its_door_forgot_is_never_named_again(self):
        for place in (None, 1):
            card = self.computer(self.left, place)
            for back in list(range(32)) * 8:
                self.assertNotEqual(ar._own_second(card, 1_800_000_000, 1_800_000_000 - back), 1_800_000_000 - back)

    def one_second_for_all(self):
        self.enterContext(patch.object(ar, "_own_second", lambda card, now, forgotten=None: self.began))
        self.began = int(ar.time.time())

    def test_a_node_tells_the_second_computer_that_this_search_is_not_its_own(self):
        self.one_second_for_all()
        self.same_second(self.left, self.left)

    def test_so_does_the_node_of_the_second_computer(self):
        """The first search reached it a moment before."""
        self.one_second_for_all()
        done = []
        first = self.computer(self.left, None, meanwhile=lambda: done or done.append(second.compute(theirs)))
        second = self.computer(self.right, None)
        mine, theirs = self.takes(first, self.left)[0], self.takes(second, self.right)[0]
        self.assertTrue(first.compute(mine))
        self.assertEqual((done, self.searched[once.key(mine)]), ([False], 1))
        self.assertIsNone(ar._search_second(second, theirs)[1], "it keeps no search that is not its own")

    def test_a_lost_reply_never_makes_a_computer_leave_its_own_search(self):
        a, lost = self.computer(self.left, 0), []
        task, exchange = self.takes(a, self.left)[0], a._open_audit_exchange

        def once_lost(head, action, body):
            reply = exchange(head, action, body)
            if "since" in body.get("answers", {}) and not lost:
                lost.append(reply)
                raise OSError("reply lost")
            return reply
        with patch.object(a, "_open_audit_exchange", once_lost):
            self.assertTrue(a.compute(task))
        self.assertEqual(self.searched[once.key(task)], 1)

    def test_the_second_named_is_kept_by_a_restart(self):
        card = self.computer(self.left, 2)
        task = self.takes(card, self.left)[0]
        since, kept = ar._search_second(card, task)
        self.assertIsNone(kept)
        self.now += 30
        self.assertEqual(ar._search_second(card, task)[0], since)
        self.now -= 29  # its door forgot it at once: another second all the same
        self.assertNotEqual(ar._search_second(card, task, forgotten=since)[0], since)


def load_tests(loader, tests, pattern):
    return loader.loadTestsFromNames([f"TwoComputers.{name}" for name in vars(TwoComputers) if name.startswith("test_")],
                                     sys.modules[__name__])


if __name__ == "__main__":
    unittest.main()
