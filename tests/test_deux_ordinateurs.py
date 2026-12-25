"""Two computers of one identity ask for the same audit in the same second (Astra, report 7, 24 Dec 2026).

A search is its miner and its second: the node took the two for one search asked twice, said yes to both, and the audit
was computed twice. The cards of one computer are told apart by their shared folder; two computers share none."""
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

    def test_two_cards_never_name_the_same_second(self):
        """Whatever the second, and never far from the clock nor ahead of it."""
        cards = [self.computer(self.left, place) for place in range(4)]
        for second in range(1_800_000_000, 1_800_000_040):
            named = [ar._own_second(card, second) for card in cards]
            self.assertEqual(len(set(named)), 4)
            self.assertTrue(all(0 <= second - one < ar.SECOND_LANES for one in named))

    def test_the_second_named_is_kept_by_a_restart(self):
        card = self.computer(self.left, 2)
        task = self.takes(card, self.left)[0]
        since, kept = ar._search_second(card, task)
        self.assertIsNone(kept)
        self.now += 30
        self.assertEqual(ar._search_second(card, task)[0], since)
        self.now -= 29  # its door forgot it at once: a later second all the same
        self.assertGreater(ar._search_second(card, task, fresh=since)[0], since)


def load_tests(loader, tests, pattern):
    return loader.loadTestsFromNames([f"TwoComputers.{name}" for name in vars(TwoComputers) if name.startswith("test_")],
                                     sys.modules[__name__])


if __name__ == "__main__":
    unittest.main()
