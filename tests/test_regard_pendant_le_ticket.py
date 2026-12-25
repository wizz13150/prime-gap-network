"""A card keeps looking at its node while it computes a ticket, even once it holds audits (trial essai144-g, 24 Dec 2026).

Since 23 December the audits are taken as a ticket starts (Alex). The background lookup stopped at the first one: the
card then gave back one audit a ticket where two are due, and its own reports were neither opened for their auditors nor
given their rosettes before the end of the ticket (miner E27: 16 minutes)."""
from contextlib import contextmanager, nullcontext
from dataclasses import replace
import tempfile
import threading
from time import monotonic, sleep
from types import SimpleNamespace
import unittest
from unittest import mock

import test_audit_lookup_before_ticket as base  # sets the engine path
import autonomous_rounds as rounds  # noqa: E402
import compact_audit_worker as worker  # noqa: E402
import light_ticket_cycle as cycle  # noqa: E402


def slot(number, place=0, beacon="b"):
    report = SimpleNamespace(request=f"{number}", identity=bytes([number]))
    return rounds.Slot(SimpleNamespace(draw=SimpleNamespace(report=report, beacon=beacon)), place)


class Door:
    """A node that hands out audits as the real one: three at most, the ones this miner holds already offered again."""

    def __init__(self, miner, appear, refuse=(), lose=None, back=None, late=()):
        self.miner, self.appear, self.refuse, self.late = miner, appear, set(refuse), late
        self.lose, self.back = lose, back  # (audit, second of the ticket)
        self.looks, self.held, self.done, self.begun = [], [], [], None
        handoff = miner.handoff
        handoff.autonomous = self
        handoff._open_audit_work = self.work
        handoff._see_ticket_rosettes = handoff._resume_open_scan = lambda: None
        handoff._archive_candidate = lambda head: None
        handoff._open_audit_reports = lambda archive, remaining=None: {}
        handoff._apply_open_audit_work = lambda *a, **k: ""
        handoff._offer_rosettes_aside = lambda cancelled: self.looks.append(("rosettes", monotonic()))
        handoff.prepare_gold_candidates = lambda *a, **k: None
        handoff.take_gold_batch = lambda *a, **k: ()
        handoff.compute = self.compute
        self.search, miner.miner.compute_planned = miner.miner.compute_planned, self.searched

    def searched(self, *args):
        self.begun = self.begun or monotonic()
        return self.search(*args)

    def work(self, head, held):
        self.looks.append(("work", monotonic()))
        return {"autonomous": True, "head_hash": head}

    def assignments(self, handoff, head, work):
        now = monotonic() - self.begun if self.begun else -1
        waiting = [slot(n) for n, at in sorted(self.appear.items()) if now >= at and n not in self.done]
        mine = [task for task in waiting if task.job.draw.report.identity[0] in self.held]
        return tuple(replace(task, late=task.job.draw.report.identity[0] in self.late)
                     for task in mine + [task for task in waiting if task not in mine])[:3]

    def tell_taken(self, *args, **kwargs):
        return True

    def take_ahead(self, handoff, task):
        number = task.job.draw.report.identity[0]
        if number in self.refuse:
            self.refuse.discard(number)
            self.appear.pop(number)
            if self.back and self.back[0] == number:
                self.appear[number] = self.back[1]  # its other miner left it
            return False
        if number not in self.held:
            self.held.append(number)
        return True

    def holds(self, handoff, task):
        if self.lose and self.begun and monotonic() - self.begun >= self.lose[1]:
            self.held.remove(self.lose[0])
            if self.lose[0] in self.late:
                self.miner.handoff.gave_back(slot(self.lose[0]))  # its door called it late (_keep_ahead)
            else:
                self.appear.pop(self.lose[0])
            self.lose = None
        return task.job.draw.report.identity[0] in self.held

    def compute(self, audit, submit=None):
        if audit.job.draw.report.identity[0] not in self.held:
            self.miner.note("refused")
            return False
        self.done.append(audit.job.draw.report.identity[0])
        self.miner.note("audit")
        return True


class TheCardKeepsLooking(unittest.TestCase):
    def ticket(self, appear, ends_known=None, **options):
        """ends_known: the second of the first ticket at which its card says that it ends soon."""
        @contextmanager
        def progress(prepare, check):
            timer = threading.Timer(ends_known, prepare)
            timer.start()
            try:
                yield
            finally:
                timer.cancel()
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(worker, "rules_for", lambda genesis: SimpleNamespace(open_audits=True)):
            miner = base.Miner(folder)
            miner.progress = progress if ends_known else lambda *a: nullcontext()  # else nothing asks near its end
            door = Door(miner, dict(appear), **options)
            miner.run()
            before = [what for what, _ in miner.events[miner.order("ready 1"):miner.order("search 1")]]
            idle = miner.at("search 1") - miner.at("ready 1")
            during = [what for what, at in door.looks if miner.at("search 0") + 0.7 < at < miner.at("ready 1")]
            return door, before.count("audit"), idle, during

    def test_the_card_completes_its_audits_during_the_ticket(self):
        door, audits, idle, during = self.ticket({1: 0, 2: 1.5, 3: 1.5, 4: 1.5})
        self.assertEqual(door.done[:3], [1, 2, 3], "one audit a ticket where two are due")
        self.assertEqual(audits, 3)
        self.assertEqual(len(door.done), len(set(door.done)), "an audit already held was computed twice")
        self.assertLess(idle, 0.5)
        self.assertIn("work", during, "its own reports were no longer followed")
        self.assertIn("rosettes", during)

    def test_an_audit_that_appears_during_the_ticket_is_taken_without_another_request(self):
        door, audits, _, _ = self.ticket({1: 1.5, 2: 1.5})
        self.assertEqual((door.done[:2], audits), ([1, 2], 2))

    def test_a_refused_audit_is_neither_kept_nor_computed(self):
        door, audits, _, _ = self.ticket({1: 0, 2: 1.5, 3: 1.5}, refuse=(2,))
        self.assertEqual((door.done[:2], audits), ([1, 3], 2))

    def test_an_audit_refused_as_the_ticket_starts_leaves_its_place(self):
        """Astra, report 7: three offered, two refused, and the card counted three: it took nothing more for the whole
        ticket, reports waiting."""
        door, audits, idle, _ = self.ticket({1: 0, 2: 0, 3: 0, 4: 1.5, 5: 1.5}, refuse=(2, 3))
        self.assertEqual((sorted(door.done[:3]), audits), ([1, 4, 5], 3))
        self.assertNotIn("refused", [what for what, _ in door.miner.events], "asked again for nothing")
        self.assertLess(idle, 0.5)

    def test_an_audit_lost_during_the_ticket_is_replaced(self):
        door, audits, _, _ = self.ticket({1: 0, 2: 0, 3: 0, 4: 1.5}, lose=(3, 1.2))
        self.assertEqual((sorted(door.done[:3]), audits), ([1, 2, 4], 3))

    def test_an_audit_refused_then_free_again_is_computed_once(self):
        door, _, _, _ = self.ticket({1: 0, 2: 0}, refuse=(2,), back=(2, 1.5))
        self.assertEqual(door.done[:2], [1, 2])
        self.assertEqual(len(door.done), len(set(door.done)))

    def test_a_late_audit_is_left_to_free_cards_until_the_ticket_ends(self):
        """It reserves the others as its ticket starts; seconds before its end it is the next free card."""
        door, audits, idle, _ = self.ticket({1: 0, 2: 0}, late=(1,), ends_known=base.SEARCH - 0.6)
        self.assertEqual((door.held[:2], sorted(door.done[:2]), audits), ([2, 1], [1, 2], 2))
        self.assertLess(idle, 0.5)
        door, audits, _, _ = self.ticket({1: 0, 2: 0}, late=(1,))
        self.assertEqual((door.done[0], audits), (2, 1), "its end is not known: it leaves it")

    def test_an_audit_given_back_is_not_asked_for_again_as_the_ticket_ends(self):
        door, audits, idle, _ = self.ticket({1: 0, 2: 0, 3: 1.5}, late=(1,), ends_known=0.1, lose=(1, 1.0))
        self.assertEqual(len(door.done), len(set(door.done)))
        self.assertNotIn("refused", [what for what, _ in door.miner.events])
        self.assertLess(idle, 0.5)

    def test_a_full_card_takes_nothing_more_and_still_looks(self):
        door, audits, _, during = self.ticket({1: 0, 2: 0, 3: 0, 4: 0, 5: 0})
        self.assertEqual((door.done[:3], audits), ([1, 2, 3], 3))
        self.assertIn("work", during)

    def test_a_look_under_way_as_the_ticket_ends_never_holds_the_card_nor_loses_its_audit(self):
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(worker, "rules_for", lambda genesis: SimpleNamespace(open_audits=True)):
            miner = base.Miner(folder)
            miner.progress = lambda *a: nullcontext()
            door = Door(miner, {1: 0, 2: 1.5})
            take = door.take_ahead

            def slow(handoff, task):
                taken = take(handoff, task)
                if task.job.draw.report.identity[0] == 2:
                    sleep(max(0, door.begun + base.SEARCH + 1.5 - monotonic()))  # the door answers after the ticket
                return taken
            door.take_ahead = slow
            miner.run()
            self.assertLess(miner.at("search 1") - miner.at("ready 1"), 0.5)
            self.assertEqual(door.done, [1, 2], "taken, so computed: nobody else can")

    def test_two_audits_in_hand_never_wait_behind_a_look_under_way(self):
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(worker, "rules_for", lambda genesis: SimpleNamespace(open_audits=True)):
            miner = base.Miner(folder)
            miner.progress = lambda *a: nullcontext()
            door = Door(miner, {1: 0, 2: 0, 3: 1.5})
            take = door.take_ahead

            def slow(handoff, task):
                taken = take(handoff, task)
                if task.job.draw.report.identity[0] == 3:
                    sleep(max(0, door.begun + base.SEARCH + 2 - monotonic()))
                return taken
            door.take_ahead = slow
            miner.run()
            self.assertLess(miner.at("search 1") - miner.at("ready 1"), 0.5)
            self.assertEqual(door.done, [1, 2, 3])

    def test_an_error_on_one_audit_leaves_the_others_open_to_this_card(self):
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(worker, "rules_for", lambda genesis: SimpleNamespace(open_audits=True)):
            miner = base.Miner(folder)
            miner.progress = lambda *a: nullcontext()
            door = Door(miner, {1: 0, 2: 1.5, 3: 1.5})
            compute = miner.handoff.compute

            def failing(audit, submit=None):
                if audit.job.draw.report.identity[0] == 2:
                    raise RuntimeError("the card failed")
                return compute(audit, submit)
            miner.handoff.compute = failing
            with self.assertRaises(RuntimeError):
                miner.run()
            self.assertEqual(sorted(door.held), [1, 2, 3])
            self.assertEqual(miner.handoff._extra_in_hand, set(), "filtered for ever, held closed to everybody")

    def test_an_ended_plan_computes_what_the_looks_had_taken(self):
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(worker, "rules_for", lambda genesis: SimpleNamespace(open_audits=True)):
            miner = base.Miner(folder)
            miner.progress = lambda *a: nullcontext()
            door = Door(miner, {1: 0, 2: 1.5})
            search = miner.miner.compute_planned

            def over(assignment, *args):
                search(assignment, *args)
                raise cycle.TicketHourOver("its hour is over")
            miner.miner.compute_planned = over
            with self.assertRaises(cycle.TicketHourOver):
                miner.run()
            self.assertEqual(door.done, [1, 2])


if __name__ == "__main__":
    unittest.main()
