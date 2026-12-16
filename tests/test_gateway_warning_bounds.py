"""GX: bounded diagnostics and process exit against an occupied log, offline."""
from contextlib import closing
import sqlite3
import tempfile
from pathlib import Path
import subprocess
import sys
from threading import Barrier, Event, Thread, current_thread
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / part) for part in ("src/engine/gold", "src/protocol", "src/engine/runtime_host")]

import gold_gateway_server as gateway


def one_error(message):
    server = object.__new__(gateway.GoldGatewayServer)

    def expire():
        raise gateway.CoreObservationError(message)

    server.gateway = SimpleNamespace(expire_due_reports=expire)
    outcomes = iter((False, True))
    server._maintain_audit_deadlines(SimpleNamespace(wait=lambda _: next(outcomes)))


class WarningBounds(unittest.TestCase):
    def test_same_process_concurrent_and_sequential_restarts_share_writers(self):
        release = Event()
        started = [Event(), Event()]
        written, created, restarts, errors = [], [], [], []

        def write(source, *args):
            written.append((source, args))
            started[source].set()
            release.wait()

        def create(**kwargs):
            thread = Thread(**kwargs)
            created.append(thread)
            return thread

        def both(i):
            one_error(str(i))
            gateway.restart_when_present(SimpleNamespace(is_file=lambda: True),
                                         lambda: restarts.append(i), Event())

        barrier = Barrier(8)

        def producer(i):
            try:
                barrier.wait(timeout=5)
                both(i)
            except Exception as error:
                errors.append(error)

        audit = SimpleNamespace(warning=lambda *a: write(0, *a))
        sink = SimpleNamespace(warning=lambda *a: write(1, *a), getLogger=lambda _: audit)
        with patch.object(gateway, "logging", sink), patch.object(gateway, "Thread", create):
            workers = [Thread(target=producer, args=(i,), daemon=True) for i in range(8)]
            try:
                for worker in workers:
                    worker.start()
                self.assertTrue(all(event.wait(3) for event in started))
                for worker in workers:
                    worker.join(1)
                    self.assertFalse(worker.is_alive())
                self.assertEqual(errors, [])
                self.assertCountEqual(restarts, range(8))
                self.assertEqual(len(created), 2)
                for i in range(8, 24):
                    both(i)
                self.assertCountEqual(restarts, range(24))
                self.assertEqual(len(created), 2)
                self.assertTrue(all(w.daemon and w.is_alive() for w in created))
            finally:
                release.set()
                for worker in workers + created:
                    worker.join(2)
            self.assertEqual(len(written), 2, "stale diagnostics queued behind a blocked sink")
            both(24)
            for writer in created:
                writer.join(2)
                self.assertFalse(writer.is_alive())
            self.assertEqual(len(written), 4)
            self.assertCountEqual([channel for channel, _ in written], [0, 0, 1, 1])
            self.assertIn("24", next(args for source, args in written[2:] if source == 0))

    def test_thread_creation_error_cannot_prevent_restart_or_retry(self):
        restarted, logged = Event(), Event()
        writers = []

        def write(*args):
            writers.append(current_thread())
            logged.set()

        with patch.object(gateway, "logging", SimpleNamespace(warning=write)):
            with patch.object(gateway.Thread, "start", side_effect=RuntimeError("busy")):
                gateway.restart_when_present(SimpleNamespace(is_file=lambda: True), restarted.set, Event())
            self.assertTrue(restarted.is_set())
            self.assertFalse(logged.is_set())
            gateway.restart_when_present(SimpleNamespace(is_file=lambda: True), restarted.set, Event())
            self.assertTrue(logged.wait(2))
            writers[0].join(2)

    def test_audit_warnings_distinguish_recovery_from_repeated_error(self):
        calls, writers = [], []
        outcomes = iter(("A", "A", None, "A", "B"))

        def write(message, error):
            writers.append(current_thread())
            calls.append(error)

        def expire():
            msg = next(outcomes)
            if msg is not None:
                raise gateway.CoreObservationError(msg)

        server = object.__new__(gateway.GoldGatewayServer)
        server.gateway = SimpleNamespace(expire_due_reports=expire)
        polls = iter(range(6))
        created = []

        def create(**kwargs):
            thread = Thread(**kwargs)
            created.append(thread)
            return thread

        def wait(_):
            if created:
                created[-1].join(2)
            return next(polls) == 5

        sink = SimpleNamespace(getLogger=lambda _: SimpleNamespace(warning=write))
        with patch.object(gateway, "logging", sink), patch.object(gateway, "Thread", create):
            server._maintain_audit_deadlines(SimpleNamespace(wait=wait))
            self.assertEqual(calls, ["A", "A", "B"])
            self.assertFalse(any(w.is_alive() for w in writers))


class MaintenanceTransaction(unittest.TestCase):
    def test_shutdown_joins_the_open_transaction_until_commit(self):
        path = Path(self.enterContext(tempfile.TemporaryDirectory())) / "transaction.sqlite"
        opened, release, joining, returned = Event(), Event(), Event(), Event()
        joins, active = [], []

        class Probe(Thread):
            def join(self, timeout=None):
                joins.append(timeout)
                joining.set()
                super().join(timeout)

        def commit():
            active.append(current_thread())
            with closing(sqlite3.connect(path)) as db, db:
                db.execute("CREATE TABLE probe (x INTEGER)")
                db.execute("BEGIN IMMEDIATE")
                db.execute("INSERT INTO probe VALUES (1)")
                opened.set()
                release.wait()

        def run():
            server.serve_forever()
            returned.set()

        server = object.__new__(gateway.GoldGatewayServer)
        server.gateway = SimpleNamespace(ticket_assignments=object(), work_signer=None, expire_due_reports=commit)
        server.audit_deadline_poll_seconds = .01
        with patch.object(gateway, "Thread", Probe), \
             patch.object(gateway._PooledTlsServer, "serve_forever", lambda *_: opened.wait(3)):
            serving = Thread(target=run, daemon=True)
            serving.start()
            try:
                self.assertTrue(opened.wait(3))
                self.assertTrue(joining.wait(3))
                self.assertEqual(joins, [None])
                self.assertFalse(returned.is_set())
                with closing(sqlite3.connect(path)) as db:
                    self.assertEqual(db.execute("SELECT COUNT(*) FROM probe").fetchone(), (0,))
            finally:
                release.set()
                serving.join(3)
                for worker in active:
                    Thread.join(worker, 3)
        self.assertTrue(returned.is_set())
        with closing(sqlite3.connect(path)) as db:
            self.assertEqual(db.execute("SELECT COUNT(*) FROM probe").fetchone(), (1,))


# Run the actual --serve-gold exit path with the listener and gateway setup
# replaced. Neither a socket nor an identity file is opened by the fixture.
DRIVER = r"""
import logging, os, sys, threading
from types import SimpleNamespace
sys.path[:0] = PATHS
import gold_gateway_server as gateway
import desktop_light_worker

stalled = threading.Event()
restart = threading.Event()
seen = []

class Blocked(logging.Handler):
    def emit(self, record):
        stalled.set()
        threading.Event().wait()

class Marker:
    def is_file(self):
        seen.append(1)
        if len(seen) == 1 and MODE == 'retry':
            raise OSError('temporary')
        return True

def expire():
    raise gateway.CoreObservationError("test observation")

def serve(_):
    logging.root.handlers[:] = [Blocked()]
    if MODE in ('audit', 'lookup'):
        if MODE == 'lookup':
            gateway.logging = SimpleNamespace(getLogger=Blocked().emit)
        server = object.__new__(gateway.GoldGatewayServer)
        server.gateway = SimpleNamespace(ticket_assignments=object(), work_signer=None, expire_due_reports=expire)
        server.audit_deadline_poll_seconds = .01
        gateway._PooledTlsServer.serve_forever = lambda *_: stalled.wait(3)
        server.serve_forever()
    else:
        gateway.restart_when_present(Marker(), restart.set, threading.Event(), interval=.01)
        assert restart.is_set() and len(seen) == (2 if MODE == 'retry' else 1)
    assert stalled.wait(3)
    os.write(1, b'gateway returned while log still blocked\n')
    return CODE

gateway.main = serve
sys.argv = ["pgn-light-worker", "--serve-gold"]
raise SystemExit(desktop_light_worker.main())
"""


class StalledExit(unittest.TestCase):
    def test_real_worker_exit_codes(self):
        import desktop_light_worker
        import horizon_core_rpc
        import gold_chain_rules

        paths = list(dict.fromkeys(str(Path(m.__file__).resolve().parent)
                                   for m in (gateway, desktop_light_worker, horizon_core_rpc, gold_chain_rules)))
        paths += [p for p in sys.path if Path(p).name in ("gold", "runtime_host", "protocol")]
        for mode in ("audit", "lookup", "retry", "present"):
            for code in (0, 3):
                with self.subTest(mode=mode, code=code):
                    script = f"MODE={mode!r}\nCODE={code}\nPATHS={paths!r}\n" + DRIVER
                    result = subprocess.run([sys.executable, "-B", "-I", "-c", script],
                                            timeout=10, capture_output=True)
                    self.assertEqual(result.returncode, code, result.stderr[-400:])
                    self.assertIn(b"gateway returned while log still blocked", result.stdout)
                    self.assertNotIn(b"Fatal Python error", result.stderr)


if __name__ == "__main__":
    unittest.main()
