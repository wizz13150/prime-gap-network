"""17 Dec 2026, private bench of 762d54a6: 13 audits of 107 were computed twice.

The machine that only audits is handed three audits, keeps one, and had signed for the three: it came back to the
third 124 s later, when its two minutes were over, and a miner took it too. A take is now signed for what is kept,
again as each search begins, and a miner leaves the audit its node knows another one is computing."""
from collections import Counter
from contextlib import closing
from dataclasses import replace
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import sqlite3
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
            # Taken as a search since bench zero-doublon64: on a node alone, the first machine keeps its place.
            self.assertIn(actor, self.names(self.left))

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
        """Fable, 18 Dec 2026: a node that starts hears the first one only, also while the take of the other
        one's ticket is still in force."""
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
        announced = [(node, kind._item(piece)[0]["actor"]) for node in (self.left, self.right)
                     for kind in [node.relay.kinds[ar.SEARCH_TAKEN]] for piece in kind.pieces()]
        self.assertEqual([actor for _, actor in announced], [winner])  # by the node that told it to go on

    def test_two_searches_crossed_unseen_the_second_learns_it_while_computing(self):
        """19 Dec 2026, bench zero-doublon5 (D and E09, ticket 43, slot 0): the two searches began 1.2 s apart and
        their takes reached the other door after its 3 s wait. Both went on. While they compute, each asks its door
        again (SEARCH_CHECK_SECONDS): on both doors, exactly one of them is told to stop, the same one."""
        first, second = self.left.miner(m.A), self.right.miner(m.B)
        mine, theirs = self.takes(first, self.left)[0], self.takes(second, self.right)[0]
        self.assertEqual(key(mine), key(theirs))
        crossed, begun = [], []

        def meanwhile():  # B begins while A's door waits, and nobody talks meanwhile: the crossing goes unseen
            if not begun:
                begun.append(True)
                crossed.append(second.autonomous.tell_taken(second, None, (theirs,), int(ar.time.time())))
        self.waited = meanwhile
        began = int(ar.time.time())
        crossed.append(first.autonomous.tell_taken(first, None, (mine,), began))
        self.assertEqual(crossed, [True, True], "both went on: the crossing was not seen in time")
        self.waited = lambda: None
        self.talk(self.left, self.right)
        firsts = [first.autonomous.still_first(first, mine, began), second.autonomous.still_first(second, theirs, began)]
        self.assertEqual(sorted(firsts), [False, True])
        self.talk(self.left, self.right)
        again = [first.autonomous.still_first(first, mine, began), second.autonomous.still_first(second, theirs, began)]
        self.assertEqual(again, firsts, "asked again: the same answer, nothing held anew")

    def test_two_cards_of_one_identity_never_compute_one_audit(self):
        """20 Dec 2026, bench zero-doublon7 (E02, two cards, audit 4de03ed1): card 1 began the audit; card 0, done
        with its ticket 4 s later, began the same one. The door took the second search for the first one asked
        again. A search is its miner and its second: the later card is told to stop, and still_first agrees."""
        card1, card0 = self.left.miner(m.A), self.left.miner(m.A)
        mine, sibling = self.takes(card1, self.left)[0], self.takes(card0, self.left)[0]
        self.assertEqual(key(mine), key(sibling))
        began = int(ar.time.time())
        self.assertTrue(card1.autonomous.tell_taken(card1, None, (mine,), began))
        self.assertFalse(card0.autonomous.tell_taken(card0, None, (sibling,), began + 4))
        self.assertTrue(card1.autonomous.still_first(card1, mine, began))
        self.assertFalse(card0.autonomous.still_first(card0, sibling, began + 4))

    def test_a_miner_cut_while_searching_takes_its_audit_again(self):
        """Bench zero-doublon31 (ALEX, 20 Dec 2026, report 02b72341, place 1): A's miner began the search, the bench cut
        its Core 8 s later (audit_closed). Back 402 s later it asked with a new second; its own search, still held by
        its door for an hour, ranked first, and the audit it held was never computed. The same search is taken again,
        on its first second (Astra)."""
        back, task, sent = self.cut_while_searching()
        self.now += 402
        self.assertTrue(back.compute(task), "the audit this miner held is computed when it comes back")
        self.assertEqual(self.searched[key(task)], 2)
        self.assertEqual(set(sent), {sent[0]}, "one search, one second: never prolonged")
        self.assertTrue(any(answers.get(task.slot) is not None and answers[task.slot].actor == m.A
                            for answers in self.left.service.autonomous.answers.values()), "its answer is kept")

    def cut_while_searching(self):
        """A's miner, cut halfway through its search of its first audit (the bench's Core cut): (worker, task, the
        seconds it asked its door with)."""
        class WorkerInterrupted(Exception):
            pass
        cut = []

        def meanwhile():
            if not cut:
                cut.append(True)
                raise WorkerInterrupted("the Core is cut")
        back = self.auditor(self.left, m.A, 18, meanwhile)
        task = self.takes(back, self.left)[0]
        sent = []
        exchange = back._open_audit_exchange

        def watched(head, action, payload):
            if "since" in payload.get("answers", {}):
                sent.append(payload["answers"]["since"])
            return exchange(head, action, payload)
        back._open_audit_exchange = watched
        try:
            back.compute(task)
        except WorkerInterrupted:
            pass
        self.assertEqual(cut, [True])
        return back, task, sent

    def test_a_door_silent_when_the_miner_comes_back_keeps_its_first_second(self):
        """Astra, 20 Dec 2026: two exchanges timed out at +402 s were taken for a refusal, and a new second replaced
        the first one its door still held: the audit was never computed. Silence keeps the first second."""
        back, task, sent = self.cut_while_searching()
        talk = back._open_audit_exchange

        def silent(head, action, payload):
            if "since" in payload.get("answers", {}):
                raise OSError("timed out")
            return talk(head, action, payload)
        self.now += 402
        back._open_audit_exchange = silent
        self.assertFalse(back.compute(task))
        self.assertEqual(self.searched[key(task)], 1)
        back._open_audit_exchange = talk
        self.now += 30
        self.assertTrue(back.compute(task))
        self.assertEqual(self.searched[key(task)], 2)
        self.assertEqual(set(sent), {sent[0]}, "the same second: the same hour, never prolonged")

    def test_an_answer_waiting_to_be_sent_is_never_computed_again(self):
        """Astra, 20 Dec 2026: its sending queued, the same place taken again (another card, a restart) was
        computed a second time and sent twice. It is only sent, once at a time."""
        first = self.auditor(self.left, m.A, 18)
        task = self.takes(first, self.left)[0]
        queued = []
        self.assertTrue(first.compute(task, submit=queued.append))
        self.assertEqual(len(queued), 1)
        self.assertTrue(first.compute(task, submit=queued.append))
        self.assertEqual(len(queued), 1, "one sending at a time")
        with patch.object(ar, "_sending", set()):  # the miner restarted: its queue is gone, the answer kept on disk
            self.assertTrue(first.compute(task, submit=queued.append))
        self.assertEqual(len(queued), 2)
        self.assertEqual(self.searched[key(task)], 1, "computed once")
        self.assertTrue(queued[1]())
        self.assertTrue(any(answers.get(task.slot) is not None and answers[task.slot].actor == m.A
                            for answers in self.left.service.autonomous.answers.values()))

    def test_an_answer_on_a_new_draw_is_sent_while_the_old_one_still_is(self):
        """Astra, 20 Dec 2026 (on cce409da): the old draw's answer waiting to be sent, the audit computed again on
        the draw a neighbour's answer chose; the new answer stayed on disk unsent. One sending per draw."""
        first = self.left.miner(m.A)
        task = self.takes(first, self.left)[0]
        moved = replace(task, job=replace(task.job, draw=replace(task.job.draw, beacon="ab" * 32)))
        queued, body = [], dict(request="00" * 32, answers={})
        since = int(ar.time.time())
        self.assertTrue(first.autonomous._send_kept(first, task, since, body, queued.append))
        self.assertTrue(first.autonomous._send_kept(first, moved, since, body, queued.append))
        self.assertEqual(len(queued), 2, "the new draw's answer is sent too")
        self.assertTrue(first.autonomous._send_kept(first, moved, since, body, queued.append))
        self.assertEqual(len(queued), 2, "one sending at a time per draw")

    def test_a_take_its_core_cannot_check_for_a_moment_is_kept_and_nobody_struck(self):
        """Astra, 20 Dec 2026 (bench zero-doublon33, Core calls up to 3 s): a neighbour's take this node's Core could
        not check in time was refused as forged and its sender struck; the audit could be handed to another miner.
        It is judged again later, and held then."""
        from light_gateway import CoreObservationError
        signer, failed = self.right.gateway.work_signer, []
        check = signer.verify

        def slow(actor, signature, message):
            if not failed:
                failed.append(True)
                raise CoreObservationError("Core could not verify the early audit signature")
            return check(actor, signature, message)
        signer.verify = slow
        first = self.left.miner(m.A)
        task = self.takes(first, self.left)[0]
        self.assertTrue(first.autonomous.tell_taken(first, None, (task,), int(ar.time.time())))
        self.talk(self.left, self.right)
        self.assertEqual(failed, [True])
        self.now += 5
        self.talk(self.left, self.right)
        self.assertEqual(self.right.relay.relay.stats["invalid"], 0, "nobody struck")
        self.right.service.step()
        other = self.right.miner(m.B)
        self.assertNotIn(key(task), {key(t) for t in self.takes(other, self.right)}, "held at the other door too")

    def test_a_search_is_never_taken_again_once_its_place_is_answered(self):
        """Astra, 20 Dec 2026: with its first second, a search answered already was still accepted by its door. A
        search goes on only while its place has no answer and no receipt."""
        first = self.left.miner(m.A)
        task = self.takes(first, self.left)[0]
        seconds = []
        exchange = first._open_audit_exchange

        def watched(head, action, payload):
            if "since" in payload.get("answers", {}):
                seconds.append(payload["answers"]["since"])
            return exchange(head, action, payload)
        first._open_audit_exchange = watched
        self.assertTrue(first.compute(task))
        self.now += 5
        self.assertFalse(first.autonomous.tell_taken(first, None, (task,), seconds[0]))

    def test_a_search_the_door_cannot_hold_never_goes_on(self):
        """Astra and Fable, 20 Dec 2026 (bench zero-doublon5, ticket 43): after a one-block fork, D's door no longer
        knew the draw a search named and answered accepted=True holding nothing; a second miner was handed the same
        audit. A search goes on only once this door holds it; with no answer at all, it never begins either."""
        first = self.left.miner(m.A)
        mine = self.takes(first, self.left)[0]
        orphan = replace(mine, job=replace(mine.job, draw=replace(mine.job.draw, beacon="ab" * 32)))
        self.assertFalse(first.autonomous.tell_taken(first, None, (orphan,), int(ar.time.time())))
        request, slot = key(mine)
        held = [who for report, slots in self.left.service.autonomous.held.items() if report[0] == request
                for who, end, began in slots.get(slot, {}).values() if began is not None]
        self.assertEqual(held, [])

        def silent(*_):
            raise OSError("no door answers")
        first._open_audit_exchange = silent
        self.assertFalse(first.autonomous.tell_taken(first, None, (mine,), int(ar.time.time())))
        self.assertTrue(first.autonomous.tell_taken(first, None, (mine,)), "a take alone only paints the tables")

    def test_a_node_reading_two_close_blocks_never_holds_the_card_for_seconds(self):
        """Bench zero-doublon72, 22 Dec 2026, E07: two blocks 2 s apart, the card waited 9.1 s for its audit. Each head
        read by the node half a second late cost a fixed 3 s."""
        from light_work_client import WorkServiceUnavailable
        first = self.left.miner(m.A)
        mine, exchange, slept, refused = self.takes(first, self.left)[0], first._open_audit_exchange, [], []

        def door(head, action, payload):  # still reading until 0.6 s of waiting have passed
            if sum(slept) < 0.6:
                refused.append(head)
                raise WorkServiceUnavailable("Gateway is synchronizing")
            return exchange(head, action, payload)
        first._open_audit_exchange = door
        since = int(ar.time.time())
        with patch.object(ar.time, "sleep", slept.append):
            self.assertTrue(first.autonomous.tell_taken(first, None, (mine,), since))
        self.assertGreaterEqual(len(refused), 3)
        self.assertLessEqual(sum(slept[:len(refused)]), 1.0, slept)

    def test_a_silent_node_is_still_asked_for_nine_seconds(self):
        first, slept = self.left.miner(m.A), []
        mine = self.takes(first, self.left)[0]

        def silent(*_):
            raise OSError("no door answers")
        first._open_audit_exchange = silent
        with patch.object(ar.time, "sleep", slept.append):
            self.assertFalse(first.autonomous.tell_taken(first, None, (mine,), int(ar.time.time())))
        self.assertGreaterEqual(sum(slept), 9)

    def test_a_miner_told_to_stop_while_computing_sends_no_answer(self):
        """The native batch stops on the event its thread watches (desktop_light_worker.run_jobs): no answer is sent,
        the next work starts."""
        import threading
        import time as clock
        seen, sent = [], []

        def meanwhile():  # halfway through the batch: the event its thread watches, then time for the watch to ask
            seen.append(ar.audit_outranked())
            clock.sleep(0.3)
        first = self.auditor(self.left, m.A, 18, meanwhile)
        mine = self.takes(first, self.left)[0]
        exchange = first._open_audit_exchange

        def watched(head, action, payload):
            if "autonomous" in payload.get("answers", {}):
                sent.append(payload)
            return exchange(head, action, payload)
        first._open_audit_exchange = watched
        with patch.object(ar, "SEARCH_CHECK_SECONDS", 0.05), \
                patch.object(type(first.autonomous), "still_first", lambda *a: False):
            done = first.compute(mine)
        self.assertFalse(done)
        self.assertEqual(sent, [])
        self.assertEqual(len(seen), 1)
        self.assertIsInstance(seen[0], threading.Event)
        self.assertTrue(seen[0].is_set())
        self.assertIsNone(ar.audit_outranked(), "no event left on the thread for the next work")

    def test_a_place_full_of_takes_that_are_over_holds_a_new_search(self):
        """Fable, 18 Dec 2026: each signature holds once, so the takes that are over stayed in their place. On a hard
        report, one search after another filled it (MAX_TAKES): A was told to go on, its search held nothing, and B
        was handed the audit 130 s later."""
        first, second = self.left.miner(m.A), self.right.miner(m.B)
        mine = self.takes(first, self.left)[0]
        self.talk(self.left, self.right)
        request, slot = key(mine)
        for node in (self.left, self.right):  # the searches of the miners before them, over
            for report, slots in node.service.autonomous.held.items():
                if report[0] == request:
                    takes = slots.setdefault(slot, {})
                    for n in range(ar.MAX_TAKES - len(takes)):
                        takes["over %d" % n] = m.OWNER, 0, int(ar.time.time()) - ar.SEARCH_HOLD_SECONDS
        self.assertTrue(first.autonomous.tell_taken(first, None, (mine,), int(ar.time.time())))
        self.talk(self.left, self.right)
        self.now += ar.TAKE_HOLD_SECONDS + 10
        handed = {key(task) for task in self.takes(second, self.right)}
        self.assertTrue(handed, "nothing was handed out there")
        self.assertNotIn(key(mine), handed)

    def test_two_searches_of_one_second_rank_alike_on_two_anchors(self):
        """Fable, 18 Dec 2026: a report not yet in a block may be drawn on two anchors by two nodes (_drawn_on).
        Two searches begun in the same second are told apart by a digest: had it named the draw, each node would
        keep its own miner (both compute) or the other one (neither does, for an hour)."""
        rounds = self.right.service.autonomous
        first, second = self.left.miner(m.A), self.right.miner(m.B)
        tasks = self.takes(first, self.left)

        def flips(beacon, task):  # the digests of the two anchors order A and B the other way on that audit
            request, slot = key(task)
            return len({ar.audit_draw_key(drawn, m.A, request, slot) < ar.audit_draw_key(drawn, m.B, request, slot)
                        for drawn in (task.job.draw.beacon, beacon)}) == 2
        anchors = [(97, self.blocks[97])] + [(96, m.vectors.beacon(n)) for n in range(70, 90)]
        height, beacon, mine = next((h, b, task) for h, b in anchors for task in tasks if flips(b, task))
        self.blocks[height] = beacon
        with rounds.lock:  # the right node draws that report on a block before
            job, draw, _ = rounds.prior[key(mine)[0]]
            rounds.prior[key(mine)[0]] = (*rounds._drawn_on(job, draw, beacon, height), height)
        theirs = {key(task): task for task in self.takes(second, self.right)}
        self.assertEqual(theirs[key(mine)].job.draw.beacon, beacon)
        crossed, talked = [], []

        def meanwhile():  # both nodes wait: the takes cross meanwhile
            if not crossed:
                crossed.append(None)
                crossed[0] = second.autonomous.tell_taken(second, None, (theirs[key(mine)],), int(ar.time.time()))
            elif not talked:
                talked.append(self.talk(self.left, self.right))
        self.waited = meanwhile
        crossed.append(first.autonomous.tell_taken(first, None, (mine,), int(ar.time.time())))
        self.assertEqual(sorted(crossed), [False, True])

    def test_an_audit_two_miners_computed_is_counted(self):
        """For the bench (Fable, 18 Dec 2026): a node that holds two miners' answers to one audit counts it."""
        worker = self.auditor(self.left, m.A, 18)
        task = self.takes(worker, self.left)[0]
        self.assertTrue(worker.compute(task))
        rounds, (request, slot) = self.left.service.autonomous, key(task)
        subject = ar.prior_key(request)
        with rounds.lock:
            answer = rounds.answers[subject][slot]
            rounds._keep(subject, m.A, answer, None, {})  # its own, heard again from a neighbour
            self.assertEqual(rounds.service.stats["audit_twice"], 0)
            rounds._keep(subject, m.B, replace(answer, actor=m.B), None, {})
        self.assertEqual(self.left.service.stats["audit_twice"], 1)

    def test_a_search_held_an_hour_without_an_answer_is_counted(self):
        """For the bench (Fable, 18 Dec 2026): a search that held its audit to the end of its lease, and the audit
        got no answer meanwhile. A search that was answered is not counted."""
        stopped = self.left.miner(m.A)
        task = self.takes(stopped, self.left)[0]
        self.assertTrue(stopped.autonomous.tell_taken(stopped, None, (task,), int(ar.time.time())))
        self.talk(self.left, self.right)
        self.right.service.step()  # its neighbours are heard: it hands audits out
        self.now += ar.TAKE_HOLD_SECONDS + 1  # the takes of its ticket are over
        other = self.auditor(self.right, m.B, 18)
        self.assertTrue(other.compute(self.takes(other, self.right)[0]))
        self.now += ar.SEARCH_HOLD_SECONDS
        for _ in range(2):
            for node in (self.left, self.right):
                node.service.step()
        self.assertEqual([node.service.stats["held_idle"] for node in (self.left, self.right)], [1, 1])

    def split_draws(self, node):
        """Since bench zero-doublon54 (21 Dec 2026) every node keeps a report's draw from before its block, answered or
        not: two draws of one report come now only from a node that had not drawn it yet when its block came (the
        report reached it a moment before the block). This node is made one, so the handling of a second draw stays
        tested."""
        rounds = node.service.autonomous
        with rounds.lock:
            rounds.prior.clear()

    def test_a_draw_changed_by_an_earlier_answer_is_searched_again_on_it(self):
        """WIZZ zero-doublon15, 20 Dec 2026 (Astra's replay): D answers place 0 on the draw before the report's block
        while A searches place 1 on the block's draw. Its answer moves A's door to D's draw: A's search was stopped
        as if another miner held it, and its hold kept the audit from everybody for an hour. The door now hands A
        the same audit on that draw, with the same second."""
        l, r = self.left, self.right
        a, d = l.miner(m.A), r.miner(m.B)
        before = self.takes(d, r)
        self.split_draws(l)
        self.blocks[m.HEIGHT], l.height, r.height = m.BLOCK, m.HEIGHT, m.HEIGHT
        l.service.step(), r.service.step()
        one = next(t for t in self.takes(a, l) if t.slot == 1)
        q, rid = ar._report_key(one.job)
        zero = next(t for t in before if key(t) == (q, 0))
        since, R, seen = int(ar.time.time()), r.service.autonomous, []
        self.assertTrue(a.autonomous.tell_taken(a, None, (one,), since))
        a.autonomous.tell_taken(a, None, (one,))
        self.now, save = self.now + 11, R._save

        def before_ack():
            save()
            self.talk(r, l)
            body = dict(request=q, answers=dict(taken=[[q, rid, one.job.draw.beacon, 1]], since=since))
            seen.append(a._open_audit_exchange(a.cycle._ready_head(), "answer", body))
        with patch.object(R, "_save", side_effect=before_ack):
            self.assertTrue(d.compute(zero))
        redraw = seen[0].get("redraw") or {}
        self.assertEqual(redraw.get("draw", {}).get("beacon"), zero.job.draw.beacon, seen[0])
        self.assertEqual(redraw.get("slots"), [1])
        again = a.autonomous._redrawn(a, one, redraw)
        self.assertIsNotNone(again, "A accepts the same audit on the new draw")
        self.assertTrue(a.autonomous.tell_taken(a, None, (again,), since), "its door holds it there, same second")
        # Astra (20 Dec 2026): the bench must tell a search taken again on a new draw from an audit computed twice.
        lines = []
        traced = SimpleNamespace(_detailed_status=True, status=lambda message, **packet: lines.append(packet))
        import autonomous_rounds
        autonomous_rounds._note_redraw(traced, one, again, since)
        self.assertEqual(lines[0]["phase"], "audit_redrawn")
        self.assertEqual((lines[0]["audit_slot"], lines[0]["since"], lines[0]["first_sent"]), (1, since, False))
        self.assertNotEqual(lines[0]["beacon_before"], lines[0]["beacon_after"])
        self.assertEqual(lines[0]["request_id"], str(one.job.draw.report.request))

    def replaced_block(self, holds, begun_in_it=False):
        """Bench zero-doublon66, 22 Dec 2026, ticket 378: two blocks 71. The report was in the one that lost, 35 s
        after its audit began; the other one held it too. A search of it goes on, and nobody else is handed it."""
        rival, moved = m.vectors.beacon(99), []

        def losing_block():
            self.blocks[m.HEIGHT] = m.BLOCK
            for node in (self.left, self.right):
                node.height = m.HEIGHT
                node.service.step()
            self.talk(self.left, self.right)

        def meanwhile():
            if not moved:
                moved.append(key(task))
                if not begun_in_it:
                    losing_block()
                self.assertNotIn(moved[0][0], self.left.service.autonomous.prior, "in a block")
                self.blocks[m.HEIGHT] = rival
                if holds:
                    self.block = dict(self.block, hash=rival)
                    self.enterContext(patch.object(m, "BLOCK", rival))
                for node in (self.left, self.right):
                    node.service.step()
                self.talk(self.left, self.right)
                for node in (self.left, self.right):
                    self.assertNotIn(moved[0], [key(t) for t in self.takes(node.miner(m.OWNER), node)],
                                     "an audit under way is handed to nobody else")
        worker = self.auditor(self.left, m.A, 18, meanwhile)
        if begun_in_it:
            losing_block()
        task = self.takes(worker, self.left)[0]
        self.assertEqual(task.job.placed.block, m.BLOCK if begun_in_it else None)
        self.assertTrue(worker.compute(task), self.events)
        self.assertTrue(moved)
        for node in (self.left, self.right):
            node.service.step()
            self.assertNotIn(moved[0], [key(t) for t in self.takes(node.miner(m.OWNER), node)], "it has its answer")
        self.once(1)

    def test_a_report_whose_block_is_replaced_keeps_its_searches(self):
        self.replaced_block(holds=True)

    def test_a_report_back_out_of_a_block_keeps_its_searches(self):
        self.replaced_block(holds=False)

    def test_a_search_begun_in_the_block_that_lost_is_kept_in_the_other(self):
        self.replaced_block(holds=True, begun_in_it=True)

    def test_a_search_begun_in_the_block_that_lost_is_kept_out_of_a_block(self):
        self.replaced_block(holds=False, begun_in_it=True)

    def gold_after_ticket(self, later, under_way=False, begun_in_it=False, refused=False):
        """Bench zero-doublon73, 22 Dec 2026, ticket 906: a report whose Gold still waited for its block was held by
        another Gold's block, then won one 10 s later (or once its ticket was settled). Core reads a second audit
        there, of the same report: its draw, answers and searches follow it, nobody computes them again."""
        number, member = next((n, p) for n, p in sorted(self.placed.items()) if p.path)
        at, nodes = m.HEIGHT + later, (self.left, self.right)
        request = member.deposit.report.request
        gold = replace(member, height=at, block=m.vectors.beacon(80 + later), position=0, path=())

        def second_place(node):
            index, rpc = node.service.autonomous.index, node.gateway.rpc.call
            advance = index.advance

            def advanced(*args):
                done = advance(*args)
                if at in index.blocks:
                    index.blocks[at] = gold.block, (gold,)
                return done

            def core(method, args):
                if method == "getpgngoldauditdraw" and args[0] == number and len(args) == 2:  # the Gold's own; the
                    # ticket's, asked with its block, says audited: settled, or superseded by this Gold
                    return dict(rpc(method, args), claim_block=gold.block, beacon=gold.block, seed=m.open_audit_seed(
                        m.CHAIN, gold.block, request, member.deposit.report.identity[::-1].hex()), audited=False,
                        window=shown.RULES.draw.window(node.height - at))
                if method == "pgnpreviewearlyaudit" and node.height >= at:
                    for height, beacon in self.blocks.items():
                        if not refused and shown.RULES.prior_anchor_allowed(at, height):
                            job = ar.AuditJob.from_prior_draw(
                                shown.RULES, ar.Placed(gold.deposit, None, None, 0, ()), height,
                                dict(node.draw(gold, beacon), prior=True, universal=True)).placed_in(gold)
                            try:
                                job.verify(m.key, bytes.fromhex(args[7]), m.verify)
                            except ValueError:
                                continue
                            return dict(answers_verified=True, autonomous_opening_verified=True, request_id=request,
                                        report_id=gold.deposit.report.identity[::-1].hex(), challenge_anchor=beacon,
                                        receipt_hex=args[7])
                    raise shown.CoreRpcError(-25, "Early audit author outside the draw")
                return rpc(method, args)
            index.advance, node.gateway.rpc.call = advanced, core

        def blocks(first, last):
            for height in range(first, last + 1):
                self.blocks[height] = m.BLOCK if height == m.HEIGHT else m.vectors.beacon(80 + height - m.HEIGHT)
                for node in nodes:
                    node.height = height
                    node.service.step()
                self.talk(*nodes)
        for node in nodes:
            second_place(node)
        moved = []

        def meanwhile():
            if under_way and not moved and key(task)[0] == request:
                moved.append(key(task))
                blocks(m.HEIGHT + begun_in_it, at)
                for node in nodes:
                    self.assertNotIn(moved[0], [key(t) for t in self.takes(node.miner(m.OWNER), node)],
                                     "an audit under way is handed to nobody else")
        worker = self.auditor(self.left, m.A, 18, meanwhile)
        if begun_in_it:  # nodes that see this report in the block only: its audits are drawn on the block itself
            for node in nodes:
                with closing(sqlite3.connect(node.database)) as db, db:
                    db.execute("DELETE FROM compact_gold_deposits")
                node.service.step()
            blocks(m.HEIGHT, m.HEIGHT)
            self.assertFalse(any(job.prior for job, _ in self.left.service.autonomous.jobs.values()))
        while tasks := self.takes(worker, self.left):
            for task in tasks:  # the other tickets are settled by those blocks: a search of theirs may stop
                self.assertTrue(worker.compute(task) or key(task)[0] != request, self.events)
        if not under_way:
            blocks(m.HEIGHT + begun_in_it, at)
        for node in nodes:
            node.service.step()
            if refused:
                node.service.step()
                self.assertEqual(node.service.autonomous.jobs[request][0].draw.beacon, gold.block, "Core's own draw")
                self.assertNotIn(request, node.service.autonomous.answers, "its audits are open again")
                continue
            self.assertIn(request, node.service.autonomous.jobs, "the Gold waits for its audit")
            self.assertEqual(len(node.service.autonomous.answers[request]), 2, "the two answers it already had")
            self.assertFalse(self.takes(node.miner(m.OWNER), node))
            self.assertIn(request, node.service.receipt_pieces, "Core accepts these two answers for the Gold")
        self.assertEqual([] if refused else [self.searched[request, slot] for slot in (0, 1)],
                         [] if refused else [1, 1], "each audit is computed once")

    def test_a_ticket_then_gold_of_the_next_block_keeps_its_audits(self):
        self.gold_after_ticket(1)

    def test_a_ticket_then_gold_of_the_next_block_keeps_its_searches(self):
        self.gold_after_ticket(1, under_way=True)

    def test_a_settled_ticket_then_gold_keeps_its_audits(self):
        self.gold_after_ticket(2)

    def test_audits_drawn_on_the_ticket_s_own_block_follow_its_gold(self):
        self.gold_after_ticket(1, begun_in_it=True)

    def test_searches_drawn_on_the_ticket_s_own_block_follow_its_gold(self):
        self.gold_after_ticket(1, under_way=True, begun_in_it=True)

    def test_audits_drawn_on_a_settled_ticket_s_own_block_follow_its_gold(self):
        self.gold_after_ticket(2, begun_in_it=True)

    def test_answers_core_refuses_for_the_gold_are_not_kept(self):
        """Fable, 22 Dec 2026: other auditors drawn for the Gold on the same block. Its audits are done again."""
        self.gold_after_ticket(1, begun_in_it=True, refused=True)

    def test_answers_core_refuses_for_the_gold_of_a_settled_ticket_are_not_kept(self):
        self.gold_after_ticket(2, begun_in_it=True, refused=True)

    def test_an_answer_to_a_report_out_of_its_hour_then_placed_is_kept(self):
        """Fable, 18 Dec 2026: A searches a report not yet in a block; its hour ends, then a block that was mined
        before holds it. Core draws it on that block; A's answer, drawn on the anchor before, is never lost."""
        moved = []

        def meanwhile():
            if not moved:
                moved.append(key(task)[0])
                for node in (self.left, self.right):
                    with closing(sqlite3.connect(node.database)) as db, db:
                        db.execute("UPDATE compact_gold_deposits SET deadline=0")
                    node.service.step()
                self.assertNotIn(moved[0], self.left.service.autonomous.prior, "still in its hour")
                self.blocks[m.HEIGHT] = m.BLOCK
                for node in (self.left, self.right):
                    node.height = m.HEIGHT
                    node.service.step()
        worker = self.auditor(self.left, m.A, 18, meanwhile)
        task = self.takes(worker, self.left)[0]
        self.assertTrue(worker.compute(task), self.events)
        self.assertTrue(moved)
        rounds, (request, slot) = self.left.service.autonomous, key(task)
        kept = [answers.get(slot) for subject, (job, _) in rounds.jobs.items() if job.draw.report.request == request
                for answers in [rounds.answers.get(subject, {})]]
        self.assertEqual([answer.actor for answer in kept], [m.A], "kept under its place, on the draw it names")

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
        """Its route knows no `since` (a door older than Beta 134, 0efdbd83): the miner signs the take it knows,
        which paints the audit there, but never computes on a take alone (Astra, review of 20 Dec 2026): the audit
        stays offered and a miner whose door holds its search computes it."""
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
        sent = []
        self.assertFalse(first.compute(mine, submit=sent.append))
        self.assertEqual(sent, [], "nothing computed, nothing sent")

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
