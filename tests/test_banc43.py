"""Bench zero-doublon43-w25 (20 Dec 2026): ticket 28 kept one audit only, its other one held for an hour by a miner
its door had told "no"; a reservation 6 s late, each write of the 29 nodes waiting for the disk."""
from contextlib import closing
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import socket
import sqlite3
import sys
import tempfile
import threading
import time
from time import sleep
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double as jamais
import autonomous_rounds as ar
import gold_gateway_server as server

m, key = jamais.m, jamais.key


class DrawChangedWhileTheDoorWaits(jamais.OneSearchPerAudit):
    def started(self):
        """D holds place 0 on the draw before the report's block; A is handed place 1 on the block's draw."""
        l, r = self.left, self.right
        a, d = self.auditor(l, m.A, 20), self.auditor(r, m.B, 20)
        zero = self.takes(d, r)
        self.split_draws(l)  # A's door had not drawn the report yet when its block came (bench 54)
        self.blocks[m.HEIGHT], l.height, r.height = m.BLOCK, m.HEIGHT, m.HEIGHT
        l.service.step(), r.service.step()
        one = next(t for t in self.takes(a, l) if t.slot == 1)
        zero = next(t for t in zero if key(t) == (one.job.draw.report.request, 0))
        self.assertNotEqual(zero.job.draw.beacon, one.job.draw.beacon)
        done = []

        def answered():  # D's answer arrives while A's door waits for the takes that may cross A's
            if not done:
                done.append(None)
                done[0] = d.compute(zero)
                self.talk(l, r)
        return a, one, answered

    def complete(self, task):
        """Both audits of this report are here, on both nodes."""
        self.talk(self.left, self.right)
        request = task.job.draw.report.request
        for node in (self.left, self.right):
            rounds = node.service.autonomous
            found = next(s for s, (job, _) in rounds.jobs.items() if job.draw.report.request == request)
            self.assertEqual(sorted(rounds.answers[found]), [0, 1])

    def test_the_search_goes_on_and_the_audit_is_answered(self):
        """The next question of the search, while the card computes, brings the new draw: it is done on that one."""
        a, one, answered = self.started()
        self.waited = answered
        samples = a.autonomous.samples

        def slow(*args):
            compute = samples(*args)

            def one_sample(*interval):
                sleep(0.2)
                return compute(*interval)
            return one_sample
        with patch.object(ar, "SEARCH_CHECK_SECONDS", 0.02), patch.object(a.autonomous, "samples", slow):
            self.assertTrue(a.compute(one), "told no, A left; its place stayed held for an hour, on every node")
        self.complete(one)

    def test_an_answer_on_the_former_draw_frees_its_place(self):
        """The draw changes as the answer travels: the door keeps it aside and its place is handed out again."""
        a, one, answered = self.started()
        tell = a.autonomous.tell_taken

        def told(*args):  # changed as soon as the yes is given: while it is awaited, the yes brings the new draw
            said = tell(*args)
            answered()
            return said
        with patch.object(a.autonomous, "still_first", return_value=True), patch.object(a.autonomous, "tell_taken", told):
            self.assertTrue(a.compute(one))
        self.talk(self.left, self.right)
        for node in (self.left, self.right):
            self.assertEqual(node.service.autonomous._holders(ar._report_key(one.job), 1, searching=True), set())
        self.now += ar.TAKE_HOLD_SECONDS  # D had taken both places of the report: its take of this one is over
        again = [t for t in self.takes(a, self.left) if key(t) == key(one)]
        self.assertEqual(len(again), 1, "handed out again")
        self.assertTrue(a.compute(again[0]))
        self.complete(one)

    def test_a_dispute_on_the_former_draw_frees_its_place(self):
        a, one, answered = self.started()
        self.waited = answered
        since = int(ar.time.time())
        self.assertTrue(a.autonomous.tell_taken(a, None, (one,), since))
        rounds, report = self.left.service.autonomous, ar._report_key(one.job)
        self.assertEqual(rounds._holders(report, 1, searching=True), {m.A})
        with rounds.lock:
            rounds._keep_on(*report, m.A, one.job, m.HEIGHT, SimpleNamespace(slot=1, actor=m.A), b"points", {})
        self.assertEqual(rounds._holders(report, 1, searching=True), set())

    def test_two_lost_replies_never_leave_a_place_held(self):
        """Astra, 20 Dec 2026: the door holds the search and its two replies are lost. The miner left."""
        a = self.auditor(self.left, m.A, 20)
        one, exchange, asked = self.takes(a, self.left)[0], a._open_audit_exchange, []

        def lost(head, action, body):
            reply = exchange(head, action, body)
            if "since" in body.get("answers", {}) and len(asked) < 2:
                asked.append(reply)
                raise OSError("reply lost")
            return reply
        with patch.object(a, "_open_audit_exchange", lost):
            self.assertTrue(a.compute(one))
        self.assertEqual(self.searched[key(one)], 1)

    def test_a_door_that_refuses_is_not_asked_again(self):
        a = self.auditor(self.left, m.A, 20)
        one, asked = self.takes(a, self.left)[0], []

        def refused(*_):
            asked.append(1)
            error = OSError("HTTP 400")
            error.http_status = 400
            raise error
        with patch.object(a, "_open_audit_exchange", refused):
            self.assertFalse(a.autonomous.tell_taken(a, None, (one,), int(ar.time.time())))
        self.assertEqual(len(asked), 2)

    def test_head_change_or_busy_is_not_a_negative_decision(self):
        from light_work_client import WorkConnectionError, WorkHeadChanged, _RetryableWorkResponse
        a = self.auditor(self.left, m.A, 20)
        one = self.takes(a, self.left)[0]
        since = int(ar.time.time())
        for status, retry in ((409, True), (429, True), (400, False), (409, False)):
            with self.subTest(status=status, retry=retry):
                asked = []

                def transient(head, action, body):
                    asked.append(body["answers"])
                    if len(asked) == 1:
                        raise OSError("no reply")
                    if len(asked) == 2:
                        error = WorkConnectionError("rejected")
                        if retry:
                            error = (WorkHeadChanged("head moved") if status == 409 else
                                     _RetryableWorkResponse("busy", http_status=status))
                        raise error.at(("offline", 0, None), "/v1/open-audit-answer", status)
                    return {"accepted": True}

                with patch.object(a, "_open_audit_exchange", transient):
                    self.assertEqual(a.autonomous.tell_taken(a, None, (one,), since), retry)
                self.assertEqual(len(asked), 3 if retry else 2)
                self.assertTrue(all(b == asked[0] and b["since"] == since for b in asked))

    def test_a_no_never_leaves_the_place_held(self):
        """Whatever the door answers, on every node: yes, or the place is free."""
        a, one, answered = self.started()
        self.waited = answered
        told = a.autonomous.tell_taken(a, None, (one,), int(ar.time.time()))
        self.talk(self.left, self.right)
        report = ar._report_key(one.job)
        held = [m.A in node.service.autonomous._holders(report, 1, searching=True) for node in (self.left, self.right)]
        self.assertEqual(held, [told, told])

    def test_a_lost_reply_then_the_new_draw_is_a_yes(self):
        """The first reply is lost, the second question is answered with the new draw: the search goes on."""
        a, one, answered = self.started()
        since, exchange, asked = int(ar.time.time()), a._open_audit_exchange, []

        def lost(*args):
            reply = exchange(*args)
            asked.append(reply)
            if len(asked) == 1:
                answered()
                self.now += 11
                raise OSError("reply lost")
            return reply
        with patch.object(a, "_open_audit_exchange", lost):
            self.assertTrue(a.autonomous.tell_taken(a, None, (one,), since))
        self.assertIn("redraw", asked[1])

    def test_a_new_draw_told_at_the_start_is_searched_at_once(self):
        """No second of the former draw is computed."""
        a, one, answered = self.started()
        exchange, asked = a._open_audit_exchange, []

        def lost(head, action, body):
            reply = exchange(head, action, body)
            if not asked:
                asked.append(reply)
                answered()
                self.now += 11
                raise OSError("reply lost")
            return reply
        with patch.object(a, "_open_audit_exchange", lost):
            self.assertTrue(a.compute(one))
        self.assertEqual(self.searched[key(one)], 1)
        self.complete(one)


class NodeJournal(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "publications.sqlite"
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("CREATE TABLE t(a)")

    def test_a_reader_and_a_writer_never_wait_for_each_other(self):
        journal = server.keep_journal(self.path)
        self.addCleanup(journal.close)
        with closing(sqlite3.connect(self.path, timeout=0)) as reader, \
                closing(sqlite3.connect(self.path, timeout=0, isolation_level=None)) as writer:
            reader.execute("BEGIN")
            self.assertEqual(reader.execute("SELECT count(*) FROM t").fetchone(), (0,))
            writer.execute("BEGIN IMMEDIATE")
            writer.execute("INSERT INTO t VALUES(1)")
            writer.execute("COMMIT")  # "database is locked" in the former journal
            self.assertEqual(reader.execute("SELECT count(*) FROM t").fetchone(), (0,), "its snapshot stays")
            self.assertEqual(writer.execute("PRAGMA synchronous").fetchone(), (2,), "as durable as before")

    def test_the_journal_stays_open_between_two_writes(self):
        journal = server.keep_journal(self.path)
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("INSERT INTO t VALUES(1)")
        self.assertTrue(Path(f"{self.path}-wal").exists(), "closed with each write, it would wait for the disk again")
        journal.close()
        self.assertFalse(Path(f"{self.path}-wal").exists(), "a closed node leaves one whole file")
        with closing(sqlite3.connect(self.path)) as db:
            self.assertEqual(db.execute("SELECT count(*) FROM t").fetchone(), (1,))

    def test_journal_failure_closes_the_unused_connection(self):
        opened = []
        connect = sqlite3.connect

        def busy(path, timeout, **kwargs):
            db = connect(path, timeout=0, **kwargs)
            opened.append(db)
            return db

        with closing(connect(self.path, isolation_level=None)) as other:
            other.execute("BEGIN EXCLUSIVE")
            with patch.object(server.sqlite3, "connect", busy):
                self.assertIsNone(server.keep_journal(self.path))
        self.assertEqual(len(opened), 1)
        with closing(opened[0]) as unused:
            with self.assertRaises(sqlite3.ProgrammingError):
                unused.execute("SELECT 1")

    def test_a_busy_database_never_stops_the_node(self):
        with closing(sqlite3.connect(self.path, isolation_level=None)) as other:
            other.execute("BEGIN EXCLUSIVE")
            connect = sqlite3.connect
            with patch.object(server.sqlite3, "connect", lambda p, timeout, **k: connect(p, timeout=0, **k)):
                self.assertIsNone(server.keep_journal(self.path))


class NetworkTurn(unittest.TestCase):
    def exchanges(self, interval):
        """Seconds of 100 sends and reads beside three computing threads."""
        stop = threading.Event()

        def compute():
            x = 3
            while not stop.is_set():
                x = pow(x, 65537, (1 << 521) - 1)
        threads = [threading.Thread(target=compute, daemon=True) for _ in range(3)]
        left, right = socket.socketpair()
        before = sys.getswitchinterval()
        sys.setswitchinterval(interval)
        try:
            [t.start() for t in threads]
            start = time.perf_counter()
            for _ in range(100):
                left.send(b"x" * 200), right.recv(400)
            return time.perf_counter() - start
        finally:
            stop.set()
            [t.join() for t in threads]
            sys.setswitchinterval(before)
            left.close(), right.close()

    def test_the_network_thread_is_not_kept_waiting_by_computations(self):
        self.assertLess(self.exchanges(server.SWITCH_SECONDS) * 2, self.exchanges(0.005))

    def test_the_node_starts_with_it(self):
        before = sys.getswitchinterval()
        self.addCleanup(sys.setswitchinterval, before)
        with self.assertRaises(SystemExit), patch("sys.stderr"):
            server.main([])
        self.assertAlmostEqual(sys.getswitchinterval(), server.SWITCH_SECONDS)


for name in dir(jamais.OneSearchPerAudit):  # run once, in their own file
    if name.startswith("test"):
        setattr(DrawChangedWhileTheDoorWaits, name, None)
if __name__ == "__main__":
    unittest.main()
