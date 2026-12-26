"""Local SQLite durability, writer ownership, and exact corpus deletion."""

import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import time
import unittest


ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src" / part) for part in ("engine/runtime_host", "engine/gold", "protocol")]

from extra_corpus_store import (
    CorpusDeletionRefused, CorpusDriveUnavailable, CorpusStore, CorpusWriterBusy,
    ReportIdentity, read_deletion_confirmation,
)


GENESIS = "a" * 64
REPORT = ReportIdentity(GENESIS, "physical-request", "owner", "a2")


def verify(_report, _index, _gaps):
    return True


def child(mode, path, ready):
    if mode == "writer":
        try:
            with CorpusStore(path, GENESIS):
                raise AssertionError("Another process unexpectedly acquired the writer")
        except CorpusWriterBusy:
            print("Corpus writer already active")
            return

    def pause():
        ready.write_text(mode, encoding="utf-8")
        time.sleep(20)

    with CorpusStore(path, GENESIS) as store:
        if mode == "committed-37":
            for index in range(37):
                assert store.write_centile(REPORT, index, (), verify) == "saved"
            pause()
        else:
            store.write_centile(REPORT, 0, (), verify)
            if mode == "before-check":
                store.write_centile(REPORT, 1, (), lambda *_: pause())
            elif mode == "inside-sqlite":
                store._db.create_function("pause_test", 0, pause)
                store._db.execute("""
                    CREATE TEMP TRIGGER pause_write AFTER INSERT ON centiles
                    BEGIN SELECT pause_test(); END
                """)
                store.write_centile(REPORT, 1, (), verify)
            elif mode == "committed-before-announce":
                store.write_centile(REPORT, 1, (), verify)
                pause()
            else:
                raise AssertionError(mode)


class CorpusStoreTests(unittest.TestCase):
    def setUp(self):
        area = tempfile.TemporaryDirectory(prefix="extra-corpus-test-", dir=ROOT)
        self.addCleanup(area.cleanup)
        self.root = Path(area.name) / "extra-corpus"
        self.root.mkdir()

    def kill_at(self, mode):
        ready = self.root.parent / "ready"
        command = [sys.executable, "-B", __file__, "--child", mode, str(self.root), str(ready)]
        with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as process:
            try:
                deadline = time.monotonic() + 24
                while not ready.is_file() and process.poll() is None and time.monotonic() < deadline:
                    time.sleep(.02)
                reached = ready.is_file()
            finally:
                if process.poll() is None:
                    process.kill()
                stdout, stderr = process.communicate(timeout=5)
        self.assertTrue(reached, stdout + stderr)
        self.assertNotEqual(process.returncode, 0)

    def test_real_kill_after_37_then_resume_63(self):
        self.kill_at("committed-37")
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store._db.execute("PRAGMA journal_mode").fetchone(), ("wal",))
            self.assertEqual(store._db.execute("PRAGMA synchronous").fetchone(), (2,))
            saved = store.read_coverage(REPORT, verify).verified
            self.assertEqual(saved, frozenset(range(37)))
            for index in sorted(set(range(100)) - saved):
                self.assertEqual(store.write_centile(REPORT, index, (), verify), "saved")
            self.assertEqual(store.read_coverage(REPORT, verify).verified, frozenset(range(100)))
        print("Process killed: 37 committed, 63 resumed, 100 reverified")

    def test_cut_after_candidate_before_verification(self):
        self.kill_at("before-check")
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.read_centiles(REPORT, verify), {0: ()})

    def test_cut_in_sqlite_after_insert_before_commit(self):
        self.kill_at("inside-sqlite")
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.read_centiles(REPORT, verify), {0: ()})

    def test_cut_after_commit_before_announcement(self):
        self.kill_at("committed-before-announce")
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.read_centiles(REPORT, verify), {0: (), 1: ()})

    def test_other_process_cannot_acquire_writer(self):
        ready = self.root.parent / "unused"
        command = [sys.executable, "-B", __file__, "--child", "writer", str(self.root), str(ready)]
        with CorpusStore(self.root, GENESIS):
            output = subprocess.run(command, capture_output=True, text=True, timeout=8, check=True)
            self.assertEqual(output.stdout.strip(), "Corpus writer already active")

    def test_sqlite_full_leaves_previous_commit(self):
        with CorpusStore(self.root, GENESIS) as store:
            store.save_inventory("1" * 64, {REPORT: {}}, [(REPORT, {})])
            self.assertEqual(store.write_received_centile(REPORT, 0, (), verify), "saved")
            pages, = store._db.execute("PRAGMA page_count").fetchone()
            store._db.execute(f"PRAGMA max_page_count={pages}")
            gaps = [(2**90 + 2 * index + 1, 2048) for index in range(2000)]
            with self.assertRaises(sqlite3.OperationalError) as caught:
                store.write_received_centile(REPORT, 1, gaps, verify)
            self.assertEqual(caught.exception.sqlite_errorcode, sqlite3.SQLITE_FULL)
            self.assertEqual(store.durable_inventory(), {REPORT: frozenset({0})})
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.read_centiles(REPORT, verify), {0: ()})
        print("SQLite returned SQLITE_FULL: preceding centile reverified")

    def test_received_centiles_announce_only_committed_active_reports(self):
        detached = ReportIdentity(GENESIS, REPORT.physical_request, "other-owner", REPORT.a2)
        gaps = ((1009, 160),)

        def exact(_report, index, received):
            return received == (gaps if index == 1 else ())

        with CorpusStore(self.root, GENESIS) as store:
            store.save_inventory("1" * 64, {REPORT: {}}, [(REPORT, {}), (REPORT, {})])
            self.assertEqual(store.write_received_centile(REPORT, 1, (), exact), "invalid")
            self.assertEqual(store.write_received_centile(REPORT, 0, (), lambda *_: None), "unavailable")
            self.assertEqual(store.durable_inventory(), {})
            self.assertEqual(store.read_coverage(REPORT, exact).conflicts, frozenset())
            self.assertEqual(store.write_received_centile(REPORT, 1, gaps, exact), "saved")
            self.assertEqual(store.write_received_centile(REPORT, 0, (), exact), "saved")
            self.assertEqual(store.write_received_centile(REPORT, 1, gaps, exact), "present")
            self.assertEqual(store.write_received_centile(detached, 0, (), exact), "saved")
            self.assertEqual(store.durable_inventory(), {REPORT: frozenset({0, 1})})
            self.assertEqual(store.read_verified_centile(REPORT, 0, exact), ())
            self.assertEqual(store.read_verified_centile(REPORT, 1, exact), gaps)
            self.assertIsNone(store.read_verified_centile(REPORT, 1, lambda *_: False))
            self.assertIsNone(store.read_verified_centile(REPORT, 2, exact))
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.durable_inventory(), {REPORT: frozenset({0, 1})})
            store.save_inventory("2" * 64, {detached: {}}, [(detached, {})])
            self.assertEqual(store.durable_inventory(), {detached: frozenset({0})})

    def test_unplugged_or_replaced_root_never_creates_a_corpus(self):
        with CorpusStore(self.root, GENESIS) as store:
            store.write_centile(REPORT, 0, (), verify)
            binding = json.loads(json.dumps(store.binding))
        removed = self.root.with_name("disconnected")
        self.root.rename(removed)
        with self.assertRaises(CorpusDriveUnavailable):
            with CorpusStore(self.root, GENESIS, expected_binding=binding):
                self.fail("Missing drive opened")
        self.assertFalse(self.root.exists())
        self.root.mkdir()
        with self.assertRaises(CorpusDriveUnavailable):
            with CorpusStore(self.root, GENESIS, expected_binding=binding):
                self.fail("Replacement drive opened")
        self.assertEqual(list(self.root.iterdir()), [])
        self.root.rmdir()
        removed.rename(self.root)
        with CorpusStore(self.root, GENESIS, expected_binding=binding) as store:
            self.assertEqual(store.read_centiles(REPORT, verify), {0: ()})

    def test_empty_conflict_unavailable_corruption_and_counts(self):
        original = ((1009, 160), (1013, 160), (1019, 162))

        def exact(_report, index, gaps):
            return gaps == (original if index == 2 else ())

        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.write_centile(REPORT, 0, (), exact), "saved")
            self.assertEqual(store.write_centile(REPORT, 2, original, exact), "saved")
            self.assertEqual(store.write_centile(REPORT, 1, (), lambda *_: None), "unavailable")
            self.assertEqual(store.write_centile(REPORT, 2, original, exact), "present")
            self.assertEqual(store.write_centile(REPORT, 2, original[1:], exact), "conflict")
            self.assertEqual(store.write_centile(REPORT, 2, original[1:], exact), "conflict")
            self.assertEqual(store._db.execute("SELECT COUNT(*) FROM conflicts").fetchone(), (1,))
            self.assertEqual(store.counts_by_size(REPORT, exact), {160: 2, 162: 1})
            state = store.read_coverage(REPORT, exact)
            self.assertEqual(state.verified, {0, 2})
            self.assertEqual(state.conflicts, {2})
            with store._db:
                store._db.execute("UPDATE centiles SET gaps=? WHERE centile=2", (b"\x00" * 24,))
            self.assertEqual(store.read_centiles(REPORT, exact), {0: ()})

    def test_inventory_commit_is_atomic_on_tip_change(self):
        with CorpusStore(self.root, GENESIS) as store:
            original = ("1" * 64, {REPORT: {"start": "800"}}, [(REPORT, {"ticket_number": 1})])
            store.save_inventory(*original)
            with self.assertRaisesRegex(ValueError, "Chain changed"):
                store.save_inventory("2" * 64, {}, [], check_tip=lambda: False)
            self.assertEqual(store.load_inventory(), original)

    def test_centile_commit_is_atomic_on_tip_change(self):
        candidate = ((1009, 160),)
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.write_centile(REPORT, 0, (), verify), "saved")
            self.assertEqual(store.write_centile(REPORT, 0, candidate, verify, check_tip=lambda: False),
                             "unavailable")
            self.assertEqual(store.write_centile(REPORT, 1, candidate, verify, check_tip=lambda: False),
                             "unavailable")
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.read_centiles(REPORT, verify), {0: ()})
            self.assertEqual(store.read_coverage(REPORT, verify).conflicts, frozenset())
            self.assertEqual(store.write_centile(REPORT, 1, candidate, verify, check_tip=lambda: True), "saved")

    def test_deletion_confirms_location_independently_of_writer(self):
        with self.assertRaises(CorpusDriveUnavailable):
            read_deletion_confirmation(self.root, GENESIS)
        self.assertEqual(list(self.root.iterdir()), [])
        sibling = self.root / ("b" * 64)
        sibling.mkdir()
        marker = sibling / "unrelated"
        marker.write_bytes(b"keep")
        with CorpusStore(self.root, GENESIS) as store:
            store.write_centile(REPORT, 2, (), verify)
            token = read_deletion_confirmation(self.root, GENESIS)
            self.assertEqual(token, store.deletion_confirmation())
        with CorpusStore(self.root, GENESIS, create=False) as store:
            wrong_corpus = dict(token, corpus_id="0" * 32)
            with self.assertRaises(CorpusDeletionRefused):
                store.delete_corpus(wrong_corpus)
            stranger = store.folder / "unrelated"
            stranger.write_bytes(b"keep")
            with self.assertRaises(CorpusDeletionRefused):
                store.delete_corpus(token)
            stranger.unlink()
            store.delete_corpus(token)
        self.assertFalse((self.root / GENESIS).exists())
        self.assertEqual(marker.read_bytes(), b"keep")
        with CorpusStore(self.root, GENESIS) as store:
            with self.assertRaises(CorpusDeletionRefused):
                store.delete_corpus(token)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--child"]:
        child(sys.argv[2], Path(sys.argv[3]), Path(sys.argv[4]))
    else:
        unittest.main()
