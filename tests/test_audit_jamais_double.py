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
        self.waited = lambda: None  # what happens while a node waits for the takes that may cross a search
        self.enterContext(patch.object(ar, "time", SimpleNamespace(
            time=lambda: 1.8e9 + self.now, sleep=lambda _: self.waited(), monotonic=lambda: self.now)))
        self.net.link(1, 2)
        self.left, self.right = self.node(1), self.node(2)
        for node in (self.left, self.right):
            node.service.step()
        self.enterContext(patch.object(ar, "LISTEN_SECONDS", LISTEN_SECONDS))  # from the next restart on

    def auditor(self, node, actor, seconds, meanwhile=lambda: None):
        """A miner whose audits last that long; `meanwhile` happens halfway through each of them. As the engine
        does (NativeAutonomousWorker.samples), the four centiles are searched in one batch, before any of them is
        read: nothing the miner does between two centiles can be counted on."""
        worker = node.miner(actor)
        worker.prepare_gold_candidates = lambda *a, **k: None
        worker.take_gold_batch = lambda *a, **k: ()
        perform, search = worker.autonomous.perform, worker.autonomous.compute

        def performed(cycle, task, submit):
            def samples(_, task):
                job, found = task.job, {}
                self.searched[key(task)] += 1
                for n, index in enumerate(job.draw.partitions[task.slot]):
                    if n == 2:
                        self.talk(self.left, self.right)
                        meanwhile()
                    self.now += seconds / 4
                    found[index] = search(job.start, job.end, index)
                return lambda start, end, index: found[index]
            with patch.object(worker.autonomous, "samples", samples):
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

    def test_a_search_longer_than_a_take(self):
        """Fable, 18 Dec 2026: a slow card searches one audit for 480 s, four times the take, in one batch."""
        other = self.auditor(self.right, m.B, 18)
        slow = self.auditor(self.left, m.A, 4 * ar.TAKE_HOLD_SECONDS, self.between_two_tickets(other, self.right))
        first = self.takes(slow, self.left)[0]
        self.assertTrue(slow.compute(first))
        self.assertEqual(self.searched[key(first)], 1, "searched again while the slow card was at it")

    def test_a_search_held_by_a_miner_that_stopped_is_open_an_hour_later(self):
        stopped = self.left.miner(m.A)
        task = self.takes(stopped, self.left)[0]
        stopped.autonomous.tell_taken(stopped, None, (task,), int(ar.time.time()))  # its search began, then nothing
        self.talk(self.left, self.right)
        self.right.service.step()
        other = self.right.miner(m.B)
        self.assertNotIn(key(task), {key(t) for t in self.takes(other, self.right)})
        self.now += ar.SEARCH_HOLD_SECONDS
        self.right.service.step()
        self.assertIn(key(task), {(offer["draw"]["request_id"], slot) for offer in self.right.service.autonomous.offers(
            m.B, self.right.head()["head_hash"]) for slot in offer["slots"]})

    def test_two_searches_that_crossed(self):
        """Each began on its own node in the same second, their takes crossed while the nodes waited: one of them
        goes on before its batch starts, the other one never starts it, and never both."""
        first, second = self.auditor(self.left, m.A, 18), self.auditor(self.right, m.B, 18)
        mine, theirs = self.takes(first, self.left)[0], self.takes(second, self.right)[0]
        self.assertEqual(key(mine), key(theirs))
        crossed = []

        def meanwhile():
            if not crossed:
                crossed.append(theirs)
                self.assertTrue(second.autonomous.tell_taken(second, None, (theirs,), int(ar.time.time())))
                self.talk(self.left, self.right)
        self.waited = meanwhile
        done = [first.compute(mine), second.compute(theirs)]
        self.assertEqual(len(crossed), 1)
        self.assertEqual(sorted(done), [False, True])
        self.once(1)

    def test_a_search_known_here_is_kept(self):
        """Fable, 18 Dec 2026: A was told to go on and searches; B asks 10 s later with a clock 15 s behind. It
        would rank first: a door keeps the first one it knows, as it keeps the first reservation it served."""
        second = self.right.miner(m.B)
        late = []

        def meanwhile():  # 10 s into A's search
            if not late:
                late.append(second.autonomous.tell_taken(second, None, (theirs,), int(ar.time.time()) - 15))
        first = self.auditor(self.left, m.A, 20, meanwhile)
        mine, theirs = self.takes(first, self.left)[0], self.takes(second, self.right)[0]
        self.assertEqual(key(mine), key(theirs))
        self.assertTrue(first.compute(mine))
        self.assertEqual(late, [False])
        self.once(1)

    def test_the_second_of_two_crossed_searches_holds_nothing(self):
        """Fable, 18 Dec 2026: if the first one fails, the audit is open at once, not an hour later."""
        first, second = self.left.miner(m.A), self.right.miner(m.B)
        mine, theirs = self.takes(first, self.left)[0], self.takes(second, self.right)[0]
        crossed, talked = [], []

        def meanwhile():  # both nodes wait: the takes cross meanwhile
            if not crossed:
                crossed.append(None)
                crossed[0] = second.autonomous.tell_taken(second, None, (theirs,), int(ar.time.time()))
            elif not talked:
                talked.append(self.talk(self.left, self.right))
        self.waited = meanwhile
        crossed.append(first.autonomous.tell_taken(first, None, (mine,), int(ar.time.time())))
        self.assertEqual(sorted(crossed), [False, True])
        winner = m.A if crossed[1] else m.B
        self.talk(self.left, self.right)
        request, slot = key(mine)
        for node in (self.left, self.right):
            held = [(who, end > self.now) for report, slots in node.service.autonomous.held.items()
                    if report[0] == request for who, end, began in slots.get(slot, {}).values()
                    if began is not None]
            self.assertEqual(sorted(held), sorted([(m.A, m.A == winner), (m.B, m.B == winner)]), node)

    def test_a_search_two_minutes_behind_is_ranked_alike_on_every_node(self):
        """Fable, 18 Dec 2026: B's clock is 120 s behind (its door accepts it, SKEW), the relay takes 2 s. Its
        search reaches A's node older than SKEW: a door keeps the first one it knows, a relayed one is ranked."""
        first, second = self.left.miner(m.A), self.right.miner(m.B)
        mine, theirs = self.takes(first, self.left)[0], self.takes(second, self.right)[0]
        self.assertEqual(key(mine), key(theirs))
        crossed, talked = [], []

        def meanwhile():
            if not crossed:
                crossed.append(None)
                crossed[0] = second.autonomous.tell_taken(second, None, (theirs,), int(ar.time.time()) - ar.SKEW)
            elif not talked:
                self.now += 2
                talked.append(self.talk(self.left, self.right))
        self.waited = meanwhile
        crossed.append(first.autonomous.tell_taken(first, None, (mine,), int(ar.time.time())))
        self.assertEqual(crossed, [True, False], "B began first: B alone goes on")

    def test_the_second_of_two_crossed_searches_is_not_announced(self):
        """Fable, 18 Dec 2026: a node that starts after the takes of the tickets are over hears the first one only."""
        first, second = self.left.miner(m.A), self.right.miner(m.B)
        mine, theirs = self.takes(first, self.left)[0], self.takes(second, self.right)[0]
        crossed, talked = [], []

        def meanwhile():
            if not crossed:
                crossed.append(None)
                crossed[0] = second.autonomous.tell_taken(second, None, (theirs,), int(ar.time.time()))
            elif not talked:
                talked.append(self.talk(self.left, self.right))
        self.waited = meanwhile
        crossed.append(first.autonomous.tell_taken(first, None, (mine,), int(ar.time.time())))
        self.assertEqual(sorted(crossed), [False, True])
        winner = m.A if crossed[1] else m.B
        self.talk(self.left, self.right)
        self.now += ar.TAKE_HOLD_SECONDS + 1
        announced = [(node, kind._item(piece)[0]["actor"]) for node in (self.left, self.right)
                     for kind in [node.relay.kinds[ar.SEARCH_TAKEN]] for piece in kind.pieces()]
        self.assertEqual([actor for _, actor in announced], [winner])  # by the node that told it to go on

    def test_the_takes_of_eight_successive_miners_are_kept(self):
        """762d54a6 kept the takes of eight successive miners (MAX_TAKES); the next ones hold nothing. A miner that
        searches an audit now signs three: for what it keeps, as its search begins and the old kind (93ef19f0)."""
        worker = self.auditor(self.left, m.A, 18)
        task = self.takes(worker, self.left)[0]
        self.assertTrue(worker.compute(task))
        request, slot = key(task)
        signed = [sum(len(slots.get(slot, {})) for report, slots in node.service.autonomous.held.items()
                      if report[0] == request) for node in (self.left, self.right)]
        self.assertEqual(signed[0], 3)  # its node; a neighbour hears the last one of each kind
        self.assertLessEqual(signed[1], 3)
        self.assertGreaterEqual(ar.MAX_TAKES, 8 * 3)

    def test_a_node_older_than_the_search_kind_holds_the_audit(self):
        """66007aa1 carries "taken-audit" only, and ignores the other kind without a strike (neighbour_relay:
        STALE). The miner signs that take too as its search begins (93ef19f0): the audit is not handed out there."""
        del self.right.relay.kinds[ar.SEARCH_TAKEN]
        other = self.right.miner(m.B)
        open_there = []

        def meanwhile():
            self.right.service.step()
            open_there.extend(key(task) for task in self.takes(other, self.right))
        worker = self.auditor(self.left, m.A, 18, meanwhile)
        task = self.takes(worker, self.left)[0]
        self.talk(self.left, self.right)
        self.right.service.step()  # its neighbours are heard: it hands audits out after LISTEN_SECONDS
        self.now += ar.TAKE_HOLD_SECONDS + 1  # the takes of its ticket are over
        self.assertTrue(worker.compute(task))
        self.assertTrue(open_there, "nothing was handed out there")
        self.assertNotIn(key(task), open_there)

    def test_a_take_refused_at_a_new_block_is_signed_again(self):
        """The node had read a new block: it refused the head the miner signed its take on."""
        from light_work_client import WorkConnectionError
        worker, refused = self.left.miner(m.A), []
        exchange = worker._open_audit_exchange

        def stale(head, action, body):
            if not refused and "taken" in body.get("answers", ()):
                refused.append(head)
                raise WorkConnectionError("Work service returned HTTP 400")
            return exchange(head, action, body)
        worker._open_audit_exchange = stale
        self.takes(worker, self.left)
        self.assertEqual(len(refused), 1)
        self.assertEqual(self.names(self.left), [m.A] * 3)

    def test_a_node_older_than_the_second_of_a_search(self):
        """Its route knows no `since`: the miner signs the take it knows, and the audit is held there."""
        from light_work_client import WorkConnectionError
        first, second = self.auditor(self.left, m.A, 18), self.right.miner(m.B)
        exchange = first._open_audit_exchange

        def older(head, action, body):
            if "since" in body.get("answers", ()):
                raise WorkConnectionError("Work service returned HTTP 400")
            return exchange(head, action, body)
        first._open_audit_exchange = older
        mine = self.takes(first, self.left)[0]
        self.now += ar.TAKE_HOLD_SECONDS + 1  # its first take is over: only the one signed as its search begins
        self.assertTrue(first.compute(mine, submit=lambda send: self.assertNotIn(
            key(mine), {key(t) for t in self.takes(second, self.right)}) or send()))

    def test_a_node_cut_from_its_neighbours_hears_them_first(self):
        """No restart: the network was cut, and came back, well after the node started."""
        self.now += 2 * LISTEN_SECONDS
        self.right.service.step()
        for a, b in ((1, 2), (2, 1)):
            self.net.core(a).forget(b)
        self.talk(self.left)
        self.talk(self.right)
        self.right.service.step()  # no neighbour left
        answered = self.left.miner(m.A)
        done = {key(task) for task in self.takes(answered, self.left) if answered.compute(task)}
        self.net.link(1, 2)
        self.right.relay.relay.refresh_peers()
        self.right.service.step()
        back = self.auditor(self.right, m.B, 18)
        for task in self.takes(back, self.right):
            back.compute(task)
        self.assertFalse(done & set(self.searched), "answered while it was cut")
        self.talk(self.left, self.right)
        self.now += LISTEN_SECONDS
        while tasks := self.takes(back, self.right):
            for task in tasks:
                self.assertTrue(back.compute(task))
        self.once(2 * shown.TICKETS - 3)

    def test_a_neighbour_that_comes_and_goes(self):
        """Its only neighbour reconnects every 10 s: the audits are still handed out half of the time."""
        self.right.service.step()
        self.now += LISTEN_SECONDS
        handed = 0
        for _ in range(12):
            for a, b in ((1, 2), (2, 1)):
                self.net.core(a).forget(b)
            self.right.relay.relay.refresh_peers()
            self.right.service.step()
            self.net.link(1, 2)
            self.right.relay.relay.refresh_peers()
            self.right.service.step()
            handed += bool(self.right.service.autonomous.offers(m.B, self.right.head()["head_hash"]))
            self.now += 10
        self.assertGreaterEqual(handed, 6)

    def test_a_node_without_neighbours_audits_alone_after_a_restart(self):
        self.net.remove(2)
        self.left.restart()
        self.left.service.step()
        self.assertEqual(self.takes(self.left.miner(m.A), self.left), ())
        self.now += LISTEN_SECONDS
        self.assertEqual(len(self.takes(self.left.miner(m.A), self.left)), 3)


if __name__ == "__main__":
    unittest.main()
