"""The work page names the next tickets nobody holds yet (Robert, 8 December 2026).

"Consecutive from origin" and "First unconfirmed ticket" said the same thing. The page now lists the next
unissued tickets, read from the issuers' common Work window: the ranges the chain has not settled and that
no active grant holds, lowest first. A ticket given back at its hour is free again.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_next_unissued_tickets.py
"""
from contextlib import closing
import os
from pathlib import Path
import sqlite3
from struct import pack
import sys
import tempfile
from types import SimpleNamespace
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from light_gateway import CoreObservationError  # noqa: E402
from native_active_work import NativeActiveWork  # noqa: E402
import planned_work_gateway  # noqa: E402
from planned_work_gateway import PlannedWorkGateway  # noqa: E402

GENESIS, EPOCH, TIP = "7" * 64, "e" * 64, "a" * 64
ISSUER, OTHER = "0014" + "1" * 40, "0014" + "3" * 40


class FreeRanges(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.database = Path(folder.name) / "issuer.sqlite"
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("""CREATE TABLE work_epoch_leases (epoch TEXT, owner TEXT, ordinal BLOB, proof TEXT,
                          genesis TEXT, issuer TEXT, request_id TEXT, submitted INTEGER)""")
            db.execute("""CREATE TABLE expired_gold_reports (genesis TEXT, request_id TEXT, lease_proof TEXT,
                          replacement_proof TEXT)""")
            db.execute("CREATE TABLE challenges (chain TEXT, request TEXT, owner TEXT, report TEXT)")
        self.held = {3, 4, 9}
        # The common Work window in physical order: (physical range, ordinal, issuer).
        self.window = [(2, 20, ISSUER), (3, 30, ISSUER), (4, 40, OTHER), (6, 60, OTHER), (9, 90, ISSUER),
                       (11, 110, ISSUER), (12, 120, OTHER)]

    def work(self):
        work = object.__new__(NativeActiveWork)
        work.scope = SimpleNamespace(epoch=EPOCH)
        work.authority = SimpleNamespace(script=ISSUER)
        work.frontier = SimpleNamespace(path=self.database, _observed=lambda db, scope: [
            SimpleNamespace(physical=physical) for physical in self.held])
        work._range_pages = lambda: iter(self.window)
        return work

    def test_lowest_free_ranges_first(self):
        self.assertEqual(self.work().free_ranges(3), [2, 6, 11])
        self.assertEqual(self.work().free_ranges(10), [2, 6, 11, 12])
        self.assertEqual(self.work().free_ranges(0), [])

    def test_ticket_given_back_at_its_hour_is_free_again(self):
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("INSERT INTO work_epoch_leases VALUES (?,?,?,?,?,?,?,0)",
                       (EPOCH, "0014" + "2" * 40, pack("<Q", 90), "aa", GENESIS, ISSUER, "c" * 64))
            db.execute("INSERT INTO expired_gold_reports VALUES (?,?,?,NULL)", (GENESIS, "c" * 64, "aa"))
        self.assertEqual(self.work().free_ranges(3), [2, 6, 9])

    def test_reading_changes_nothing(self):
        before = self.database.read_bytes()
        self.work().free_ranges(5)
        self.assertEqual(self.database.read_bytes(), before)


class WorkPage(unittest.TestCase):
    def gateway(self, active):
        gateway = object.__new__(PlannedWorkGateway)
        gateway.genesis = GENESIS
        gateway._unissued_refresh = planned_work_gateway.Lock()
        gateway._unissued_cache = None
        gateway.gold_lease_epoch_at = lambda head: "epoch"
        gateway.ticket_assignments = SimpleNamespace(active_epoch=active)
        return gateway

    def test_ticket_numbers_follow_ranges(self):
        calls = []
        work = SimpleNamespace(free_ranges=lambda count: calls.append(count) or [0, 5, 7])
        gateway = self.gateway(lambda gateway, tip, epoch: work)
        self.assertEqual(gateway._next_unissued_tickets({"head_hash": TIP}), ["1", "6", "8"])
        self.assertEqual(gateway._next_unissued_tickets({"head_hash": TIP}), ["1", "6", "8"])
        self.assertEqual(calls, [planned_work_gateway.NEXT_UNISSUED_TICKETS], "the list is kept a few seconds")

    def test_a_node_that_issues_nothing_says_nothing(self):
        self.assertIsNone(self.gateway(lambda gateway, tip, epoch: None)._next_unissued_tickets({"head_hash": TIP}))
        gateway = self.gateway(None)
        gateway.ticket_assignments = None
        self.assertIsNone(gateway._next_unissued_tickets({"head_hash": TIP}))

    def test_core_failure_hides_the_list(self):
        def fail(gateway, tip, epoch):
            raise CoreObservationError("The exact signed Work frontier is unavailable")
        self.assertIsNone(self.gateway(fail)._next_unissued_tickets({"head_hash": TIP}))


if __name__ == "__main__":
    unittest.main()
