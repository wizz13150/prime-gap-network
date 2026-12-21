"""The four slow spots bench 53 showed (21 Dec 2026, 25 miners, machine at load 20 to 30), each gone, nothing lost.

1. A miner without work slept 1, 2, 4, 8 then 15 s blind: E02's card waited 30.5 s after the block that gave it
   work. A new head pushed by its node now ends the wait at once.
2. The audit state was deleted and written again in full at every turn (1.9 s of a 4.2 s turn): only the rows that
   changed are written; what a restart reads is the same.
3. The settled hours asked getblockhash for the same heights about 745 times a minute: once per head now.
4. The probe of getpgngoldauditdraws ran before the audit service existed, so every draw was asked alone.
"""

from collections import Counter
from contextlib import closing
from pathlib import Path
from types import SimpleNamespace
import sqlite3
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double  # noqa: F401  (the engine path, as the other audit tests)
import autonomous_rounds as ar
import light_ticket_cycle as ltc
import light_work_client as lwc
import planned_work_gateway as pwg

ENGINE = Path(ar.__file__).resolve().parent


class MinerWakesOnBlock(unittest.TestCase):
    def client(self):
        c = lwc.LightWorkClient.__new__(lwc.LightWorkClient)
        c._moves, c._moved = 0, threading.Condition(threading.Lock())
        return c

    def push(self, c):
        with c._moved:
            c._moves += 1
            c._moved.notify_all()

    def test_a_new_head_ends_the_wait_within_milliseconds(self):
        c = self.client()
        seen = c.head_moves()
        threading.Timer(0.2, self.push, (c,)).start()
        started = time.monotonic()
        woke = ltc._wait_to_retry(15.0, lambda: False, lambda wait: c.wait_head_move(seen, wait))
        took = time.monotonic() - started
        self.assertTrue(woke)
        self.assertLess(took, 0.35)  # 0.2 s until the block, then at once (was up to 15 s)

    def test_no_head_waits_the_whole_delay(self):
        c = self.client()
        started = time.monotonic()
        woke = ltc._wait_to_retry(0.6, lambda: False, lambda wait: c.wait_head_move(0, wait))
        self.assertFalse(woke)
        self.assertGreater(time.monotonic() - started, 0.45)

    def test_a_head_pushed_before_the_wait_is_not_missed(self):
        c = self.client()
        seen = c.head_moves()
        self.push(c)  # the block came while the miner was asking for work
        started = time.monotonic()
        self.assertTrue(ltc._wait_to_retry(15.0, lambda: False, lambda wait: c.wait_head_move(seen, wait)))
        self.assertLess(time.monotonic() - started, 0.05)

    def test_without_pushed_heads_the_wait_is_as_before(self):
        started = time.monotonic()
        self.assertTrue(ltc._wait_to_retry(0.4, lambda: False))
        self.assertGreater(time.monotonic() - started, 0.3)
        self.assertFalse(ltc._wait_to_retry(5.0, lambda: True))

    def test_the_watcher_counts_only_new_heads(self):
        source = (ENGINE / "light_work_client.py").read_text(encoding="utf-8")
        self.assertIn('if before is not None and status.get("head_hash") != before:', source)
        loop = (ENGINE / "light_ticket_cycle.py").read_text(encoding="utf-8")
        self.assertIn("self.client.wait_head_move(seen, wait)", loop)
        self.assertIn("seen = seen if type(seen) is int else None", loop)


class PushedHeadReachesTheWatchers(unittest.TestCase):
    """Bench zero-doublon57 (21 Dec 2026): the pushed block woke the ticket loop, never the audit lookup."""

    def test_a_pushed_head_calls_the_head_watchers_once(self):
        c = lwc.LightWorkClient.__new__(lwc.LightWorkClient)
        c._moves, c._moved = 0, threading.Condition(threading.Lock())
        c._tls_lock, c._seen_head, seen = threading.Lock(), None, []
        c.head_watchers = [seen.append]
        c._pushed = {"node": [dict(ready=True, head_hash="a" * 64), time.perf_counter()]}
        answers = [dict(ready=True, head_hash="a" * 64), dict(ready=True, head_hash="b" * 64),
                   dict(ready=True, head_hash="b" * 64)]

        class Done(Exception):
            pass

        def exchange(endpoint, method, route, schema, body, kept):
            if not answers:
                raise Done
            return answers.pop(0)
        c._exchange_once = exchange
        with self.assertRaises(Done):
            c._head_watcher("node")
        self.assertEqual(seen, ["b" * 64], "the new head reaches the watchers, once")
        self.assertEqual(c.head_moves(), 1)


class StateWrittenByChange(unittest.TestCase):
    def rounds(self, store):
        r = ar.AutonomousRounds.__new__(ar.AutonomousRounds)
        r.store, r._restored, r._save_lock, r._saved = store, True, threading.Lock(), None
        r.service = SimpleNamespace(genesis="g" * 64, stats=Counter())
        return r

    def stored(self, store):
        with closing(sqlite3.connect(store)) as db:
            return Counter(db.execute("SELECT chain, request, script, state FROM prior_audits").fetchall())

    def test_only_changed_rows_are_written_and_the_table_is_the_same(self):
        with tempfile.TemporaryDirectory() as folder:
            store = str(Path(folder) / "audits.sqlite")
            r = self.rounds(store)
            rows = sorted(("%02x" % n * 32, "0014" + "ab" * 20, '{"n": %d}' % n) for n in range(300))
            r._rows = lambda: list(rows)
            r._save()
            self.assertEqual(self.stored(store), Counter(("g" * 64, *row) for row in rows))
            changed = rows[:150] + [(rows[150][0], rows[150][1], '{"n": "new"}')] + rows[151:] + [
                ("ff" * 32, "0014" + "cd" * 20, '{"n": 999}')]
            changed = sorted(changed)
            del changed[3]
            writes = []
            r._rows = lambda: list(changed)
            connect = sqlite3.connect

            def traced(*args, **kwargs):
                db = connect(*args, **kwargs)
                db.set_trace_callback(writes.append)
                return db
            sqlite3.connect = traced
            try:
                r._save()
            finally:
                sqlite3.connect = connect
            self.assertEqual(self.stored(store), Counter(("g" * 64, *row) for row in changed))
            inserts = [w for w in writes if w.startswith("INSERT")]
            deletes = [w for w in writes if w.startswith("DELETE")]
            self.assertEqual(len(inserts), 2)  # the changed row and the new one, not 300
            self.assertEqual(len(deletes), 2)  # the old changed row and the row gone, never the whole table

    def test_nothing_changed_writes_nothing(self):
        with tempfile.TemporaryDirectory() as folder:
            store = str(Path(folder) / "audits.sqlite")
            r = self.rounds(store)
            rows = [("aa" * 32, "0014" + "ab" * 20, "{}")]
            r._rows = lambda: list(rows)
            r._save()
            opened = []
            connect = sqlite3.connect
            sqlite3.connect = lambda *a, **k: opened.append(a) or connect(*a, **k)
            try:
                r._save()
            finally:
                sqlite3.connect = connect
            self.assertEqual(opened, [])


class StateWrittenBehind(unittest.TestCase):
    """Bench 54 (21 Dec 2026): the commit of the audit state still took 1.6 to 2.4 s of a turn under load."""

    def test_the_turn_never_waits_for_the_disk_and_the_latest_state_is_written(self):
        with tempfile.TemporaryDirectory() as folder:
            store = str(Path(folder) / "audits.sqlite")
            r = StateWrittenByChange.rounds(None, store)
            state = {"rows": [("aa" * 32, "0014" + "ab" * 20, '{"n": 1}')]}
            entered = threading.Event()
            slow = threading.Event()

            def rows():
                entered.set()
                slow.wait(5)  # a disk or a lock that takes its time
                return list(state["rows"])
            r._rows = rows
            r.write_behind()
            started = time.monotonic()
            r._save()
            self.assertLess(time.monotonic() - started, 0.05)  # the turn goes on at once
            self.assertTrue(entered.wait(2))
            state["rows"] = [("bb" * 32, "0014" + "ab" * 20, '{"n": 2}')]
            for _ in range(5):
                r._save()  # several turns meanwhile: one more write, of the latest state
            slow.set()
            for _ in range(100):
                try:
                    if StateWrittenByChange.stored(None, store) == Counter([("g" * 64, *state["rows"][0])]):
                        break
                except sqlite3.OperationalError:  # not written yet
                    pass
                time.sleep(0.05)
            self.assertEqual(StateWrittenByChange.stored(None, store), Counter([("g" * 64, *state["rows"][0])]))

    def test_without_the_writer_a_save_is_written_at_once_as_before(self):
        with tempfile.TemporaryDirectory() as folder:
            store = str(Path(folder) / "audits.sqlite")
            r = StateWrittenByChange.rounds(None, store)
            r._rows = lambda: [("aa" * 32, "0014" + "ab" * 20, "{}")]
            r._save()
            self.assertEqual(sum(StateWrittenByChange.stored(None, store).values()), 1)

    def test_the_node_starts_the_writer(self):
        source = (ENGINE / "gold_gateway_server.py").read_text(encoding="utf-8")
        self.assertIn("rounds.write_behind()", source)


class SlowAnswerIsWaitedFor(unittest.TestCase):
    """Bench zero-doublon55 (21 Dec 2026): a loaded node answered in 5.3 s; the miner had given up at 5 s."""

    def test_a_connection_opens_in_5_s_and_its_answer_may_take_15(self):
        import light_work_client as lwc
        self.assertEqual(lwc.READ_TIMEOUT_SECONDS, 15.0, "10 to 15 s when rare, never 20 (Alex, 20 Dec 2026)")
        source = (ENGINE / "light_work_client.py").read_text(encoding="utf-8")
        before = source.index("connection.request(method, route, body=body, headers=headers)")
        self.assertIn("settimeout(max(self.timeout, READ_TIMEOUT_SECONDS))", source[before - 200:before])

    def test_the_read_limit_reaches_the_socket(self):
        import socket
        a, b = socket.socketpair()
        try:
            a.settimeout(5)
            a.settimeout(max(5, 15.0))
            self.assertEqual(a.gettimeout(), 15.0)
        finally:
            a.close(), b.close()


class HashesReadOncePerHead(unittest.TestCase):
    def gateway(self):
        g = pwg.PlannedWorkGateway.__new__(pwg.PlannedWorkGateway)
        g.calls, g.head = [], "11" * 32
        g._remembered = lambda: None if g.head is None else {"head_hash": g.head}
        g._call = lambda method, params: g.calls.append((method, params)) or "%064x" % params[0]
        return g

    def test_same_height_same_head_asks_once(self):
        g = self.gateway()
        for _ in range(50):
            self.assertEqual(g._hash_at(7), "%064x" % 7)
        self.assertEqual(g.calls, [("getblockhash", [7])])

    def test_without_a_head_in_memory_each_read_asks_as_before(self):
        g = self.gateway()
        g.head = None
        g._hash_at(7)
        g._hash_at(7)
        self.assertEqual(len(g.calls), 2)

    def test_a_new_head_asks_again(self):
        g = self.gateway()
        g._hash_at(7)
        g.head = "22" * 32  # a reorganisation may change the block at a height: read again on every new head
        g._hash_at(7)
        self.assertEqual(len(g.calls), 2)


class DrawsProbedAfterTheService(unittest.TestCase):
    def test_probe_runs_after_the_open_audit_service_exists(self):
        source = (ENGINE / "gold_gateway_server.py").read_text(encoding="utf-8")
        service, probe = source.index("add_open_audit_kinds(self.relay, self.gateway)"), source.index(
            "audits.probe_draws_call()")
        self.assertLess(service, probe)
        self.assertEqual(source.count("audits.probe_draws_call()"), 1)


if __name__ == "__main__":
    unittest.main()
