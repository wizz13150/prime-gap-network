"""24 Dec 2026, private bench, N08 card w1: stopped in the middle of the audit of ticket 101, back 12 s later, it began
ticket 364 from zero. The audit it had begun waited for a whole ticket.

A card that comes back finds the audits it had begun, before its next ticket: its sibling card, busy with a ticket,
does not reserve them meanwhile, and its door hands them over even while the network's doors change."""
from pathlib import Path
from unittest.mock import patch
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double as once
import test_audit_un_proprietaire as doors

m, ar = once.m, once.ar


class WorkerInterrupted(Exception):
    pass


class Cards:
    def card(self, node, number, meanwhile=lambda: None):
        """One card of the miner A, with the folder its cards share."""
        if not hasattr(self, "shared"):
            folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
            self.addCleanup(folder.cleanup)
            self.shared = folder.name
        self.enterContext(patch("relay_open_audits.workers_active", lambda *args: True))
        worker = self.auditor(node, m.A, 18, meanwhile)
        worker.client.card_root, worker.client.worker = self.shared, number
        self.addCleanup(ar._drop_ahead, worker, -1)
        return worker

    def stopped_in_its_audit(self, node):
        """Card 1 reserves its audits, begins the first one, and its process is stopped."""
        cut = []

        def stop():
            if not cut:
                cut.append(True)
                raise WorkerInterrupted()
        card = self.card(node, 1, stop)
        tasks = self.takes(card, node)
        self.assertEqual(len(card.taken_ahead(tasks)), len(tasks))
        with self.assertRaises(WorkerInterrupted):
            card.compute(tasks[0])
        ar._drop_ahead(card, -1)  # the locks of a process end with it
        return tasks

    def comes_back(self, node, begun):
        """The first look of card 1 once restarted: it computes the audit it had begun, once."""
        back = self.card(node, 1)
        found = back.taken_ahead(self.takes(back, node))
        self.assertIn(once.key(begun), [once.key(task) for task in found], "the audit it had begun")
        before = self.searched[once.key(begun)]
        self.assertTrue(back.compute(next(task for task in found if once.key(task) == once.key(begun))))
        self.assertEqual(self.searched[once.key(begun)], before + 1)
        self.assertTrue(any(task.slot in pair and pair[task.slot].actor == m.A for task in (begun,)
                            for pair in node.service.autonomous.answers.values()))


class ASiblingCard(Cards, once.OneSearchPerAudit):
    def setUp(self):
        super().setUp()
        self.others = self.left.miner(m.B)
        theirs = self.takes(self.others, self.left)
        self.assertEqual(len(self.others.taken_ahead(theirs)), len(theirs))
        self.addCleanup(ar._drop_ahead, self.others, -1)

    def look(self, card):
        return [task for task in self.takes(card, self.left) if card.autonomous.take_ahead(card, task)]

    def test_a_card_busy_with_a_ticket_leaves_the_audits_of_a_card_that_restarts(self):
        begun = self.stopped_in_its_audit(self.left)
        sibling = self.card(self.left, 0)
        sibling.card_searching = True
        self.now += 6
        self.look(sibling)  # it could only compute them after its own ticket
        self.now += 6
        self.comes_back(self.left, begun[0])

    def test_a_card_that_never_comes_back_leaves_them_to_its_sibling(self):
        begun = self.stopped_in_its_audit(self.left)
        sibling = self.card(self.left, 0)
        sibling.card_searching = True
        self.assertFalse(self.look(sibling))
        self.now += ar.TAKE_HOLD_SECONDS + 1
        self.assertEqual({once.key(task) for task in self.look(sibling)}, {once.key(task) for task in begun})

    def test_a_free_card_goes_on_with_them_at_once(self):
        begun = self.stopped_in_its_audit(self.left)
        self.assertEqual(len(self.look(self.card(self.left, 0))), len(begun))


class DoorsThatChange(Cards, doors.OneDoorPerPlace):
    def test_a_door_that_leaves_hides_no_audit_from_the_card_that_began_it(self):
        begun = self.stopped_in_its_audit(self.left)
        self.assertTrue(begun)
        self.left.service.gateway.node_loads.doors = lambda: [("owner-left", "a"), ("owner-new", "c")]
        self.now += 12
        self.assertFalse(self.places(self.left, m.B), "no owner is sure yet: nothing new is offered")
        self.comes_back(self.left, begun[0])

    def test_a_door_that_hears_its_neighbours_again_gives_it_back_first(self):
        begun = self.stopped_in_its_audit(self.left)
        self.left.service.autonomous.offers_from = self.now + ar.LISTEN_SECONDS
        self.now += 12
        self.assertFalse(self.places(self.left, m.B), "nothing new is offered meanwhile")
        self.comes_back(self.left, begun[0])


def load_tests(loader, tests, pattern):
    return loader.loadTestsFromNames(
        [f"{case.__name__}.{name}" for case in (ASiblingCard, DoorsThatChange) for name in vars(case)
         if name.startswith("test_")], sys.modules[__name__])


if __name__ == "__main__":
    unittest.main()
