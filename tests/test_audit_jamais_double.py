"""17 Dec 2026, private bench of 762d54a6: 13 audits of 107 were computed twice.

The machine that only audits is handed three audits, keeps one, and had signed for the three: it came back to the
third 124 s later, when its two minutes were over, and a miner took it too. A take is now signed for what is kept,
again as each search begins, and a miner leaves the audit its node knows another one is computing."""
from collections import Counter
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_incident_17dec_unsigned_offer as offered
import autonomous_rounds as ar

m, shown = offered.m, offered.other.shown
LISTEN_SECONDS = ar.LISTEN_SECONDS


def key(task):
    return task.job.draw.report.request, task.slot


class OneSearchPerAudit(shown.Bench):
    node, violet = offered.BackgroundOffer.node, offered.BackgroundOffer.shown

    def setUp(self):
        super().setUp()
        self.enterContext(patch("gold_chain_rules.RULE_TABLE", ((m.CHAIN, offered.other.RULES),)))
        self.enterContext(patch.object(shown, "RULES", offered.other.RULES))
        self.enterContext(patch.object(ar, "HEAD_WAIT_SECONDS", 0))
        self.now, self.searched = 1000.0, Counter()
        self.enterContext(patch.object(ar, "time", SimpleNamespace(
            time=lambda: 1.8e9 + self.now, sleep=lambda _: None, monotonic=lambda: self.now)))
        self.net.link(1, 2)
        self.left, self.right = self.node(1), self.node(2)
        for node in (self.left, self.right):
            node.service.step()
        self.enterContext(patch.object(ar, "LISTEN_SECONDS", LISTEN_SECONDS))  # from the next restart on

    def auditor(self, node, actor, seconds, meanwhile=lambda: None):
        """A miner whose audits last that long; `meanwhile` happens halfway through each of them."""
        worker = node.miner(actor)
        worker.prepare_gold_candidates = lambda *a, **k: None
        worker.take_gold_batch = lambda *a, **k: ()
        perform, search = worker.autonomous.perform, worker.autonomous.compute

        def performed(cycle, task, submit):
            centiles = []

            def compute(*args):
                centiles.append(args)
                if len(centiles) == 1:
                    self.searched[key(task)] += 1
                if len(centiles) == 3:
                    self.talk(self.left, self.right)
                    meanwhile()
                self.now += seconds / 4
                return search(*args)
            with patch.object(worker.autonomous, "compute", compute):
                done = perform(cycle, task, submit)
            self.talk(self.left, self.right)
            return done
        worker.autonomous.perform = performed
        return worker

    def takes(self, worker, node):
        return worker.open_audit_round(node.head()["head_hash"])

    def between_two_tickets(self, worker, node):
        return lambda: [worker.compute(task) for task in self.takes(worker, node)]

    def names(self, node):
        return [actor for actor, _ in self.violet(node)]

    def once(self, count):
        self.assertEqual(sorted(self.searched.values()), [1] * count)

    def test_the_machine_that_only_audits_and_a_miner(self):
        """The bench: 60 s per audit on D, and a miner that looks for audits while D computes."""
        miner = self.auditor(self.right, m.A, 18)
        idle, stop = self.auditor(self.left, m.B, 60, self.between_two_tickets(miner, self.right)), []
        with patch.object(idle, "_sleep_until_requested", side_effect=lambda *a: stop.append(True)):
            while task := idle.prepare_until(lambda: bool(stop)):
                idle.compute(task)
        self.once(2 * shown.TICKETS)

    def test_the_machine_that_only_audits_takes_what_it_keeps(self):
        for actor, take in ((m.A, lambda idle: idle.prepare_until(lambda: False)),
                            (m.B, lambda idle: idle.try_one(lambda: False, self.left.head()["head_hash"]))):
            self.now += ar.TAKE_HOLD_SECONDS + 1
            self.assertIsNotNone(take(self.auditor(self.left, actor, 60)))
            self.assertEqual(self.names(self.left), [actor])

    def test_the_third_audit_of_a_slow_machine(self):
        """Three audits of 57 s: the third one ends 171 s after the three were taken."""
        other = self.auditor(self.right, m.B, 18)
        slow = self.auditor(self.left, m.A, 57, self.between_two_tickets(other, self.right))
        tasks = self.takes(slow, self.left)
        self.assertEqual(self.names(self.left), [m.A] * 3)  # three violet dots as its ticket starts
        for task in tasks:
            self.assertTrue(slow.compute(task))
        self.once(2 * shown.TICKETS)

    def test_both_took_it_in_the_same_second(self):
        """Report 25 of the bench: D computes it at once, A only after another audit."""
        second, later = self.auditor(self.right, m.A, 18), []
        first = self.auditor(self.left, m.B, 60, lambda: later.append(second.compute(theirs)))
        mine, theirs = self.takes(first, self.left)[0], self.takes(second, self.right)[0]
        self.assertEqual(key(mine), key(theirs))
        self.assertTrue(first.compute(mine))
        self.assertEqual(later, [False], "D is computing it")
        self.assertFalse(second.compute(theirs), "D answered it")
        self.once(1)

    def test_the_miner_that_takes_over_is_alone_too(self):
        """Report 65: D stopped, B took its audits over, and A was handed them as well."""
        stopped = self.left.miner(m.A)
        self.takes(stopped, self.left)
        self.talk(self.left, self.right)
        self.now += ar.TAKE_HOLD_SECONDS + 1
        over = {key(task) for task in self.takes(self.right.miner(m.B), self.right)}
        self.assertEqual(len(over), 3)
        self.talk(self.left, self.right)
        for node in (self.left, self.right):
            free = {(offer["draw"]["request_id"], slot) for offer in node.service.autonomous.offers(
                m.OWNER, node.head()["head_hash"]) for slot in offer["slots"]}
            self.assertFalse(free & over)

    def test_a_node_that_restarts_hears_its_neighbours_first(self):
        """The bench, 22:18:28: B came back, its miner took three audits answered while it was closed, two seconds
        before its neighbours' answers reached it. The next block settled them: 18 refusals, three answers lost."""
        self.net.remove(2)  # B is closed
        self.talk(self.left)
        answered = self.left.miner(m.A)
        done = {key(task) for task in self.takes(answered, self.left) if answered.compute(task)}
        self.assertEqual(len(done), 3)
        self.net.link(1, 2)
        self.right.restart()
        self.right.service.step()
        back = self.auditor(self.right, m.B, 18)
        for task in self.takes(back, self.right):
            back.compute(task)
        self.assertFalse(done & set(self.searched), "answered while it was closed")
        self.talk(self.left, self.right)
        self.now += LISTEN_SECONDS
        while tasks := self.takes(back, self.right):
            for task in tasks:
                self.assertTrue(back.compute(task))
        self.assertFalse(done & set(self.searched))
        self.once(2 * shown.TICKETS - 3)

    def test_a_node_without_neighbours_audits_alone_after_a_restart(self):
        self.net.remove(2)
        self.left.restart()
        self.left.service.step()
        self.assertEqual(self.takes(self.left.miner(m.A), self.left), ())
        self.now += LISTEN_SECONDS
        self.assertEqual(len(self.takes(self.left.miner(m.A), self.left)), 3)


if __name__ == "__main__":
    unittest.main()
