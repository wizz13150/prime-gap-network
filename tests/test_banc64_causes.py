"""Bench zero-doublon64 (21 Dec 2026): the root causes of its pauses, refusals and of its one double, replayed."""
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import ANY, Mock, patch
import socket
import struct
import sys
import tempfile
import threading
import time
from time import monotonic, sleep
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_oui_du_responsable as yes

import light_peer_client as peers  # noqa: E402
from light_frames import LightPeers  # noqa: E402
from light_gateway import HeadChanged  # noqa: E402
from self_reservations import SelfReservation  # noqa: E402

ar, m, once = yes.ar, yes.m, yes.once
GENESIS = "23a5458ef0b8cfadbc7071db6de3a7c1c5aacb43d8c7f21c97c8ce2ae32c5be1"
CHAIN = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"


class TheAddressBook(unittest.TestCase):

    def test_one_failure_never_drops_a_node(self):
        """E25 kept one node of four, and stopped for 192 s when that one was cut."""
        with tempfile.TemporaryDirectory() as folder:
            book = peers.AddressBook(Path(folder) / "nodes.json", GENESIS)
            nodes = [("127.0.0.1", port) for port in (1, 2, 3)]
            book.learn(nodes, private=True)
            for _ in range(peers.FORGET_AFTER - 1):
                book.forget(nodes[:1])
            self.assertEqual(set(book.nodes()), set(nodes))
            self.assertEqual(book.nodes()[-1], nodes[0], "tried last")
            book.forget(nodes[:1])
            self.assertEqual(set(book.nodes()), set(nodes[1:]))

    def test_a_node_that_served_is_kept_and_its_failures_start_again(self):
        with tempfile.TemporaryDirectory() as folder:
            book = peers.AddressBook(Path(folder) / "nodes.json", GENESIS)
            book.learn([("127.0.0.1", 1)], private=True)
            for _ in range(peers.FORGET_AFTER - 1):
                book.forget([("127.0.0.1", 1)])
            book.served(("127.0.0.1", 1))
            for _ in range(3 * peers.FORGET_AFTER):
                book.forget([("127.0.0.1", 1)])
            self.assertEqual(book.nodes(), [("127.0.0.1", 1)])


class ASilentNode(unittest.TestCase):

    def connection(self, answers_pings):
        """A node that opened its Work place, then never answers a question."""
        ours, theirs = socket.socketpair()
        self.addCleanup(theirs.close)
        link = peers.PeerConnection.__new__(peers.PeerConnection)
        link.host, link.port, link.magic, link.on_addresses = "127.0.0.1", 1, peers.TESTNET_MAGIC, None
        link._write, link._lock, link._calls = threading.Lock(), threading.Lock(), threading.Condition(threading.Lock())
        link._waiting, link._running, link._verack, link._heard = {}, 0, True, 0
        link.ready, link.closed, link.socket = threading.Event(), threading.Event(), ours
        threading.Thread(target=link._run, daemon=True).start()

        def node():
            data = b""
            try:
                while True:
                    part = theirs.recv(65536)
                    if not part:
                        return
                    data += part
                    while len(data) >= 24 and len(data) >= 24 + struct.unpack("<I", data[16:20])[0]:
                        size = struct.unpack("<I", data[16:20])[0]
                        command, payload, data = data[4:16].rstrip(b"\0"), data[24:24 + size], data[24 + size:]
                        if command == b"ping" and answers_pings:
                            theirs.sendall(peers.TESTNET_MAGIC + b"pong".ljust(12, b"\0") + struct.pack("<I", size)
                                           + peers._checksum(payload) + payload)
            except OSError:
                pass
        threading.Thread(target=node, daemon=True).start()
        self.addCleanup(link.close)
        return link

    def asked(self, answers_pings):
        link = self.connection(answers_pings)
        with patch.object(peers, "QUIET_ASK_SECONDS", .2), patch.object(peers, "DEAD_SECONDS", .3):
            began = time.monotonic()
            with self.assertRaises(peers.PeerError) as caught:
                link.ask("/v1/status", timeout=1.5)
        return link, caught.exception, time.monotonic() - began

    def test_a_dead_connection_is_left_in_seconds(self):
        link, error, seconds = self.asked(False)
        self.assertNotIsInstance(error, peers.PeerTimeout, "the same question goes to the spare node")
        self.assertTrue(link.closed.is_set())
        self.assertLess(seconds, 1.2)

    def test_a_slow_node_that_answers_a_ping_is_kept(self):
        link, error, _ = self.asked(True)
        self.assertIsInstance(error, peers.PeerTimeout)
        self.assertFalse(link.closed.is_set())

    def test_a_ready_spare_receives_the_same_question_even_when_only_work_is_silent(self):
        for route in ("/v1/self-reservation-end", "/v1/planned-gold-submit", "/v1/open-audit-answer"):
            for pong in (False, True):
                with self.subTest(route=route, pong=pong):
                    finder = peers.FullNodeFinder(CHAIN, None)
                    finder._home = self.connection(pong)
                    spare = finder._spare = Mock()
                    spare.closed.is_set.return_value = False
                    spare.ask.return_value = 200, {"accepted": True}
                    payload = {"request": "ab" * 32}
                    with patch.object(peers, "QUIET_ASK_SECONDS", .05), patch.object(peers, "DEAD_SECONDS", .08):
                        answer = finder.ask(route, payload, timeout=.35)
                    self.assertEqual(answer, (200, {"accepted": True}))
                    self.assertIs(finder.home(), spare)
                    spare.ask.assert_called_once_with(route, payload, timeout=ANY)

    def finder_with_spare(self):
        finder = peers.FullNodeFinder(CHAIN, Mock())
        home = finder._home = Mock(host="127.0.0.1", port=1)
        spare = finder._spare = Mock(host="127.0.0.1", port=2)
        home.closed.is_set.return_value = spare.closed.is_set.return_value = False
        return finder, home, spare

    def test_a_core_503_moves_a_status_read_to_the_spare(self):
        finder, home, spare = self.finder_with_spare()
        home.ask.return_value = 503, peers.error("core_observation_unavailable")
        status = {"genesis": CHAIN, "ready": True, "light_door": True, "head_height": 17}
        spare.ask.return_value = 200, status

        self.assertEqual(finder.ask("/v1/status"), (200, status))
        self.assertIs(finder.home(), spare)
        home.ask.assert_called_once_with("/v1/status", None, timeout=ANY)
        spare.ask.assert_called_once_with("/v1/status", None, timeout=ANY)

    def test_an_uncertain_allocation_is_not_replayed_on_the_spare(self):
        unavailable = (503, peers.error("core_observation_unavailable"))
        for route in ("/v1/open-audit-work", "/v1/compact-audit-take"):
            for failure in (unavailable, peers.NoWorkReply("response missing"), peers.PeerError("connection lost")):
                with self.subTest(route=route, failure=failure):
                    finder, home, spare = self.finder_with_spare()
                    if isinstance(failure, Exception):
                        home.ask.side_effect = failure
                    else:
                        home.ask.return_value = failure
                    spare.ask.return_value = 200, {"accepted": True}
                    payload = {"worker": 1}

                    result = finder.ask(route, payload)

                    home.ask.assert_called_once_with(route, payload, timeout=ANY)
                    self.assertNotIn(route, [sent.args[0] for sent in spare.ask.call_args_list])
                    self.assertEqual(result, unavailable)

    def test_a_spare_cannot_refuse_the_first_relays_uncertain_deposit(self):
        finder, home, spare = self.finder_with_spare()
        unavailable = (503, peers.error("core_observation_unavailable"))
        home.ask.return_value = unavailable
        spare.ask.return_value = 200, {"reservation": {"kept": False, "refusal": "full"}}
        payload = {"reservation": {"request": "ab" * 32}}

        self.assertEqual(finder.ask("/v1/self-reservation", payload), unavailable)
        home.ask.assert_called_once_with("/v1/self-reservation", payload, timeout=ANY)
        spare.ask.assert_called_once_with("/v1/self-reservation", payload, timeout=ANY)

    def test_only_a_self_reserved_report_is_replayed_after_a_core_503(self):
        unavailable = (503, peers.error("core_observation_unavailable"))
        owner = "0014" + "12" * 20
        lease = SelfReservation(CHAIN, owner, 7, "ab" * 32, 1_800_000_000, "01" * 16, "c2lnbmF0dXJl").lease_wire()
        other_epoch = lease[:-80] + "ed" * 32 + lease[-16:]
        for actor, proof, allowed in ((owner, lease, True), (owner, other_epoch, False),
                                      ("0014" + "34" * 20, lease, False)):
            with self.subTest(actor=actor, allowed=allowed):
                finder, home, spare = self.finder_with_spare()
                home.ask.return_value = unavailable
                spare.ask.return_value = 200, {"report_staged": True}
                payload = {"actor_script": actor, "assigned_ticket": proof}
                outcome = finder.ask("/v1/planned-report", payload)
                if allowed:
                    self.assertIs(finder.home(), spare)
                    self.assertEqual(outcome, spare.ask.return_value)
                    spare.ask.assert_called_once_with("/v1/planned-report", payload, timeout=ANY)
                else:
                    self.assertIs(finder.home(), home)
                    self.assertEqual(outcome, unavailable)
                    spare.ask.assert_not_called()

    def test_the_acceptance_of_an_audit_offer_does_not_move_to_a_spare(self):
        finder, home, spare = self.finder_with_spare()
        home.ask.side_effect = peers.NoWorkReply("response missing")
        route = "/v1/open-audit-answer"
        payload = {"answers": {"taken": {"request": "ab" * 32}}}

        self.assertEqual(finder.ask(route, payload), (503, peers.error("core_observation_unavailable")))
        self.assertIs(finder.home(), spare)
        spare.ask.assert_not_called()

    def test_finder_keeps_the_spare_it_promoted_on_a_closed_socket(self):
        finder = peers.FullNodeFinder(CHAIN, Mock())
        finder._home = Mock()
        finder._home.closed.is_set.return_value = True
        spare = finder._spare = Mock()
        spare.closed.is_set.return_value = False

        def find(**kwargs):
            finder._stop.set()
            finder._wake.set()
            return None

        with patch.object(finder, "search", side_effect=find) as search:
            finder._run()
        self.assertIs(finder.home(), spare)
        self.assertIn((spare.host, spare.port), search.call_args.kwargs["known"])


class APlaceForAMinerWithoutANode(unittest.TestCase):
    """Bench zero-doublon65: E06 had no node for 2 min 30, the spares of the others held the places."""

    def setUp(self):
        self.now = 1000.0
        self.lights = LightPeers(object(), clock=lambda: self.now, places=3)
        self.addCleanup(self.lights._pool.shutdown)
        for peer in (1, 2, 3):
            self.assertEqual(self.lights._admit(peer), (True, []))
        self.lights._working.update((1, 2))  # 3 only checks this node now and then: its spare

    def test_the_oldest_spare_gives_its_place(self):
        self.now += 50
        self.assertEqual(self.lights._admit(9), (False, [9]), "a spare that just came is left alone")
        for peer in (1, 2, 3):
            self.lights._admit(peer)
        self.now += 20
        self.assertEqual(self.lights._admit(4), (True, [3]))
        self.assertEqual(self.lights.in_use(), (3, 3), "never more than the places")

    def test_a_miner_at_work_never_gives_its_place(self):
        self.lights._working.add(3)
        for _ in range(3):
            self.now += 50
            for peer in (1, 2, 3):
                self.assertEqual(self.lights._admit(peer), (True, []))
        self.assertEqual(self.lights._admit(4), (False, [4]))


class AnAuditKeptAhead(unittest.TestCase):
    def test_preparing_the_following_audit_reuses_the_same_live_yes(self):
        worker = SimpleNamespace()
        audit = ar.AutonomousWorker(None, None, None)
        report = SimpleNamespace(request="12" * 32, identity=bytes(32))
        task = ar.Slot(SimpleNamespace(draw=SimpleNamespace(report=report, beacon="34" * 32)), 0)
        decision = ("taken", 1000, None)
        key = ar._ahead_key(worker, task)
        with patch.dict(ar._ahead, {key: (None, decision, time.monotonic())}), \
                patch.object(audit, "_take", return_value=None) as ask:
            self.assertTrue(audit.take_ahead(worker, task))
            ask.assert_not_called()
            self.assertIs(ar._ahead[key][1], decision)

    def test_silence_cannot_renew_a_search_that_has_not_begun(self):
        worker = SimpleNamespace(cycle=SimpleNamespace(_ready_head=lambda: "head"))
        audit = ar.AutonomousWorker(None, None, None)
        report = SimpleNamespace(request="12" * 32, identity=bytes(32))
        task = ar.Slot(SimpleNamespace(draw=SimpleNamespace(report=report, beacon="34" * 32)), 0)
        key, decision = ar._ahead_key(worker, task), ("taken", 1000, None)
        now = 1000

        def advance(seconds):
            nonlocal now
            now += seconds
            self.assertLessEqual(now, 1000 + ar.TAKE_HOLD_SECONDS, "still holding a search on silence")

        def silent(*args):
            raise OSError("the node is gone")

        worker._open_audit_exchange = silent
        with patch.object(ar, "time", SimpleNamespace(monotonic=lambda: now, sleep=advance)), \
                patch.dict(ar._ahead, {key: (None, decision, now)}):
            audit._keep_ahead(worker, task, None, decision)
            self.assertNotIn(key, ar._ahead)


class OneDrawPerReport(yes.TheOwnerSaysYes):
    """Ticket 227: a report reached some nodes 1 s before a block and the others with it."""

    def test_both_audits_begin_on_one_draw(self):
        q, rid, before = self.reports[0]
        key, block = (q, rid), 96
        other = self.blocks.setdefault(block, m.vectors.beacon(77))
        for late in (0, 1):
            with self.subTest(late=late):
                self.begin(lambda *_: 0.05, lasts=30)
                rounds = [node.service.autonomous for node in self.nodes]
                for i, one in enumerate(rounds):  # two nodes hold the report on another block than the two others
                    with one.lock:
                        job, draw, height = one.prior[q]
                        beacon = other if i % 2 == late else before
                        if job.draw.beacon != beacon:
                            at = one._anchor_verdict(job, beacon)
                            self.assertIs(type(at), int)
                            one.prior[q] = (*one._drawn_on(job, draw, beacon, at), at)
                self.assertEqual(len({one.prior[q][0].draw.beacon for one in rounds}), 2)
                for slot in (0, 1):
                    for one in rounds:
                        with one.lock:
                            one.offered.setdefault(ar.prior_key(q), set()).add((slot, f"0014{slot + 7:040x}"))
                    node = rounds[slot]
                    take = f"take{slot}{late}"
                    with node.lock:
                        node._hold(key, slot, f"0014{slot + 7:040x}", take, int(ar.time.time()),
                                   node.prior[q][0].draw.beacon)
                    owner = next(one for one in rounds if one._decides(one._owner_view(), key + (slot,)))
                    if owner is not node:
                        with owner.lock:
                            owner._hold(key, slot, f"0014{slot + 7:040x}", take, int(ar.time.time()),
                                        node.prior[q][0].draw.beacon)
                self.vc.run()
                self.assertEqual(len({one.prior[q][0].draw.beacon for one in rounds}), 1,
                                 "every node holds the report on one draw before any answer")
                granted = [one._granted(key, slot) for one in rounds for slot in (0, 1)]
                self.assertTrue(all(granted), "both places were given, and stay given")


class AnAuditIsNeverWaitedForNorRefused(once.OneSearchPerAudit):

    def exchanges(self, worker, before=lambda action, body: None):
        """Every question this miner asks, noted (and what happens just before it reaches its node)."""
        real, asked = worker.client.exchange_open_audit, []

        def exchange(head, action, body):
            asked.append((action, sorted(body.get("answers") or ())))
            before(action, body)
            return real(head, action, body)
        worker.client.exchange_open_audit = exchange
        return asked

    def test_an_answer_is_accepted_when_a_block_comes_while_it_travels(self):
        """5 of 487 answers were refused (The requested Gold head changed), and sent again."""
        node = self.left
        worker = node.miner(m.OWNER)
        came = []

        def ready(tip, why):
            if tip is not None and tip != node.head()["head_hash"]:
                raise HeadChanged("Expected head is no longer current")
            return node.head()
        node.gateway._ready_head = ready

        def block(action, body):
            if action == "answer" and "autonomous" in body["answers"] and not came:
                came.append(True)
                self.blocks[m.HEIGHT], node.height = m.BLOCK, m.HEIGHT
                node.service.step()
        asked = self.exchanges(worker, block)
        task = self.takes(worker, node)[0]
        with patch.object(ar, "ANSWER_ATTEMPTS", 1):
            self.assertTrue(worker.compute(task), self.events)
        self.assertEqual(came, [True])
        self.assertEqual(asked.count(("answer", ["autonomous"])), 1, "accepted at once, sent once")

    def test_an_audit_taken_during_the_ticket_begins_with_nothing_to_ask(self):
        worker = self.left.miner(m.A)
        asked = self.exchanges(worker)
        tasks = worker.taken_ahead(self.takes(worker, self.left))
        self.assertTrue(tasks)
        del asked[:]
        began, real = [], worker.autonomous._search

        def computed(*args, **options):
            began.append(list(asked))
            return real(*args, **options)
        with patch.object(worker.autonomous, "_search", computed):
            self.assertTrue(worker.compute(tasks[0]))
        self.assertEqual(began, [[]], "the card computes at once")

    def test_the_card_never_waits_for_the_last_question_of_an_audit(self):
        """Alex, 23 Dec 2026: two exchanges with the door stood between the end of an audit and the next calculation."""
        worker = self.left.miner(m.A)
        task, answered, queue = self.takes(worker, self.left)[0], threading.Event(), []
        self.assertTrue(worker.autonomous.take_ahead(worker, task))
        real = worker.autonomous.still_first

        def silent(*args):
            answered.wait(20)
            return real(*args)
        self.addCleanup(answered.set)
        with patch.object(ar, "SEARCH_CHECK_SECONDS", 0), patch.object(worker.autonomous, "still_first", silent):
            began = monotonic()
            self.assertTrue(worker.compute(task, submit=queue.append))
            self.assertLess(monotonic() - began, 5)
            answered.set()
            self.assertEqual(len(queue), 1)
            asked = self.exchanges(worker)
            self.assertTrue(queue[0]())
        self.assertEqual(asked.count(("answer", ["autonomous"])), 1)

    def test_an_audit_another_miner_holds_is_passed_over_during_the_ticket(self):
        first, second = self.left.miner(m.A), self.right.miner(m.B)
        mine, theirs = self.takes(first, self.left), self.takes(second, self.right)
        self.assertEqual(once.key(mine[0]), once.key(theirs[0]))
        self.assertTrue(first.autonomous.take_ahead(first, mine[0]))
        self.talk(self.left, self.right)
        left = second.taken_ahead(theirs)
        self.assertTrue(left)
        self.assertNotEqual(once.key(left[0]), once.key(mine[0]), "the card begins with one this miner holds")

    def test_the_cards_of_one_miner_are_offered_different_audits(self):
        """Benches 72 and 73 (22 Dec 2026): the second card was offered what the first one held, again and again. It
        waited 3 s before its ticket and began it without an audit, while other reports waited."""
        worker, rounds = self.left.miner(m.A), self.left.service.autonomous
        head = self.left.head()

        def offered(card):
            offers = rounds.offers(m.A, head["head_hash"], card=card)
            return worker.autonomous.assignments(worker, head["head_hash"], dict(head, autonomous=offers))
        cards = {}
        for card in (0, 1):
            tasks = offered(card)
            self.assertEqual(len(tasks), 3)
            for task in tasks:
                self.assertTrue(worker.autonomous.take_ahead(worker, task))
            cards[card] = {once.key(task) for task in tasks}
        self.assertFalse(cards[0] & cards[1])
        for card in (0, 1):
            self.assertEqual({once.key(t) for t in offered(card)}, cards[card], "a card that restarts finds its own")
        self.assertEqual(len(offered(2)), 3, "nothing else is left: one of those cards may have stopped")
        self.assertEqual({once.key(t) for t in offered(0)}, cards[0], "still its own")
        rounds.cards.clear()  # the node restarted: it no longer knows which card holds what
        self.assertEqual(len({once.key(t) for t in offered(1)}), 3)
        rounds.cards.clear()
        with patch.object(ar, "select_slots", lambda remaining, limit: [r for r in remaining.items() if r[1]]):
            every = {(o["draw"]["request_id"], i) for o in rounds.offers(m.A, head["head_hash"], card=1) for i in o["slots"]}
        self.assertLessEqual(cards[1], every, "a card finds its own again, as before")

    def test_an_audit_taken_as_a_ticket_begins_is_kept_until_its_end(self):
        """Bench zero-doublon44: its two minutes were over long before the end of the ticket."""
        worker, asked = self.left.miner(m.A), []
        task, real = self.takes(worker, self.left)[0], worker.autonomous.still_first

        def still_first(*args):
            asked.append(real(*args))
            return asked[-1]
        with patch.object(ar, "COMPUTING_SECONDS", 0.02), patch.object(worker.autonomous, "still_first", still_first):
            self.assertTrue(worker.autonomous.take_ahead(worker, task))
            self.waits(lambda: len(asked) >= 3)
            self.assertIn(ar._ahead_key(worker, task), ar._ahead)
            self.assertNotIn(False, asked)
            self.assertTrue(worker.compute(task))
            sleep(0.1)
            before = len(asked)
            sleep(0.1)
            self.assertEqual(len(asked), before, "nothing more is said once the card has begun it")

    def test_an_audit_its_door_no_longer_holds_is_let_go(self):
        worker = self.left.miner(m.A)
        task = self.takes(worker, self.left)[0]
        with patch.object(ar, "COMPUTING_SECONDS", 0.02), \
                patch.object(worker.autonomous, "still_first", lambda *args: False):
            self.assertTrue(worker.autonomous.take_ahead(worker, task))
            self.waits(lambda: ar._ahead_key(worker, task) not in ar._ahead)

    def waits(self, reached):
        until = monotonic() + 5
        while not reached():
            self.assertLess(monotonic(), until, "never reached")
            sleep(0.01)

    def test_an_audit_taken_long_ago_is_asked_again(self):
        worker = self.left.miner(m.A)
        task = self.takes(worker, self.left)[0]
        self.assertTrue(worker.autonomous.take_ahead(worker, task))
        self.now += ar.AHEAD_SECONDS + 1
        asked = self.exchanges(worker)
        self.assertTrue(worker.compute(task))
        self.assertIn(("answer", ["since", "taken"]), asked)


def load_tests(loader, tests, pattern):
    suite = unittest.TestSuite()
    for case in (TheAddressBook, ASilentNode, APlaceForAMinerWithoutANode, AnAuditKeptAhead):
        suite.addTests(loader.loadTestsFromTestCase(case))
    suite.addTest(OneDrawPerReport("test_both_audits_begin_on_one_draw"))
    for name in ("test_an_answer_is_accepted_when_a_block_comes_while_it_travels",
                 "test_an_audit_taken_during_the_ticket_begins_with_nothing_to_ask",
                 "test_an_audit_another_miner_holds_is_passed_over_during_the_ticket",
                 "test_an_audit_taken_as_a_ticket_begins_is_kept_until_its_end",
                 "test_an_audit_its_door_no_longer_holds_is_let_go",
                 "test_an_audit_taken_long_ago_is_asked_again"):
        suite.addTest(AnAuditIsNeverWaitedForNorRefused(name))
    return suite


if __name__ == "__main__":
    unittest.main()
