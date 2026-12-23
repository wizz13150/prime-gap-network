"""ALEX, 20 Dec 2026: the node's service read 12 MB per audit turn to find its 27 live deposits among the 1381 the chain
ever had, and that cost grew with the chain. The live ones are found by their deadline, never by reading the others."""
from contextlib import closing
from pathlib import Path
import sqlite3
import sys
import tempfile
import time
from types import SimpleNamespace
import unittest

SOURCE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SOURCE / p) for p in ("src/engine/gold", "src/engine/runtime_host", "src/protocol")]

from autonomous_rounds import AutonomousRounds
from compact_gold_batches import CompactGoldBatches

GENESIS = "ab" * 32


class LiveDeposits(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = str(Path(folder.name) / "publications.sqlite")
        # A store of the version before, with a long past.
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("""CREATE TABLE compact_gold_deposits (genesis TEXT NOT NULL, request_id TEXT NOT NULL,
                report_id TEXT NOT NULL, proof TEXT NOT NULL, deadline INTEGER NOT NULL, script BLOB NOT NULL,
                PRIMARY KEY(genesis,request_id,report_id)) WITHOUT ROWID""")
            db.execute("""CREATE TABLE compact_gold_reports (genesis TEXT NOT NULL, request_id TEXT NOT NULL,
                plan_anchor TEXT, range_hex TEXT, round INTEGER, actor_script TEXT, count_root TEXT, scientific_root TEXT,
                parent TEXT NOT NULL, signature TEXT, PRIMARY KEY(genesis,request_id))""")
            db.execute("""CREATE TABLE compact_gold_assignments (genesis TEXT NOT NULL, request_id TEXT NOT NULL,
                proof TEXT NOT NULL, PRIMARY KEY(genesis,request_id))""")
            now = int(time.time())
            db.executemany("INSERT INTO compact_gold_deposits VALUES (?,?,?,?,?,?)", (
                (GENESIS, f"{i:064x}", "r", "p", now + (3600 if i % 100 == 0 else -3600), b"s" * 3000) for i in range(1000)))
        CompactGoldBatches(SimpleNamespace(genesis=GENESIS), self.path)

    def test_the_live_deposits_are_found_without_reading_the_past(self):
        seen, connect = [], sqlite3.connect

        def traced(*a, **k):
            db = connect(*a, **k)
            db.set_trace_callback(seen.append)
            return db
        service = SimpleNamespace(genesis=GENESIS, gateway=SimpleNamespace(
            gold_settlement=SimpleNamespace(database=self.path)))
        sqlite3.connect = traced
        try:
            rows = AutonomousRounds._staged(SimpleNamespace(service=service, audited_reports=lambda: {f"{1:064x}"}))
        finally:
            sqlite3.connect = connect
        self.assertEqual(len(rows), 11, "the 10 inside their hour, and the late one whose two audits are done")
        query, = [q for q in seen if "compact_gold_deposits" in q]
        with closing(sqlite3.connect(self.path)) as db:
            plan = " ".join(row[3] for row in db.execute("EXPLAIN QUERY PLAN " + query))
        self.assertIn("deadline>?", plan)
        self.assertNotIn("SCAN compact_gold_deposits", plan)


if __name__ == "__main__":
    unittest.main()
