"""Which reports a Gold block carries when more wait than it can hold (bench zero-doublon67, 22 Dec 2026).

After 19 minutes without a block, 120 reports waited. A block had room for 42 and gave it by range number, some of it
to reports that the block before had carried already. Ticket 414 was still out six blocks later: the draw of its two
finished audits was over, and another miner computed both again. No socket, no Core."""
from contextlib import closing
from pathlib import Path
import sqlite3
import sys
import tempfile
from time import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

SOURCE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SOURCE / name) for name in ("src/engine/gold", "src/engine/runtime_host", "src/protocol")]

from light_gateway import InvalidScope
import gold_audit_proof
from gold_audit_proof import publication_receipt_budget
from planned_gold_settlement import PlannedGoldSettlement

CHAIN = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"
SCRIPT = 3684
ROOM = 77  # reports in one block here: a small room, so that some always wait

REST = gold_audit_proof.GOLD_BATCH_REST_BYTES


def request(n):
    return f"{n:064x}"


class OldestReportsFirst(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        rest = patch.object(gold_audit_proof, "GOLD_BATCH_REST_BYTES",
                            publication_receipt_budget("", "") - gold_audit_proof.MAX_GOLD_CLAIM_HEX // 2 - ROOM * (SCRIPT + 11) - 200)
        rest.start()
        self.addCleanup(rest.stop)
        self.now, self.height, self.included, self.asked = int(time()), 700, set(), []
        gateway = SimpleNamespace(genesis=CHAIN, archive_free_gold=True,
                                  ticket_assignments=SimpleNamespace(clock=lambda: self.now))
        self.settlement = gateway.gold_settlement = PlannedGoldSettlement(gateway, Path(folder.name) / "gateway.sqlite")
        self.assertIsNone(self.settlement.autonomous_admits)
        self.settlement.admitted_deposits = self.admits
        self.batches = self.settlement.batches

    def admits(self, parent, height, scripts, *, winner=None):
        """As Core answers: a report already in a block is refused, unless it is the winner's."""
        self.asked.append(len(scripts))
        return [int.from_bytes(s[:8], "big") not in self.included or i == winner for i, s in enumerate(scripts)]

    def stage(self, parent, reports):
        """reports: {number: seconds left}. The number is the range, so a small one came first until now."""
        with closing(sqlite3.connect(self.batches.database)) as db, db:
            for n, left in reports.items():
                db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                           (CHAIN, request(n), "11" * 32, f"{n:016x}", 0, "0014" + "ab" * 20, "63" * 32, "64" * 32,
                            parent, "test"))
                db.execute("INSERT INTO compact_gold_assignments VALUES (?,?,?)", (CHAIN, request(n), "proof"))
                db.execute("INSERT INTO compact_gold_deposits VALUES (?,?,?,?,?,?)",
                           (CHAIN, request(n), "id", "proof", self.now + left, n.to_bytes(8, "big").ljust(SCRIPT, b"x")))

    def block(self, parent, winner):
        with closing(sqlite3.connect(self.batches.database)) as db, db:
            key = CHAIN, parent, request(winner)
            self.batches._create(db, key, self.height)
            return {int(r, 16) for r, in db.execute("""SELECT request_id FROM compact_gold_batch_members
                WHERE genesis=? AND parent=? AND winner=?""", key)}

    def test_the_oldest_reports_enter_first(self):
        # The oldest ticket has the highest range number: it was the last to enter, it is now the first.
        self.stage("aa" * 32, {n: 3000 - n for n in range(1, 201)})
        carried = self.block("aa" * 32, 60)
        self.assertEqual(carried, {60} | set(range(200, 200 - ROOM + 1, -1)))

    def test_the_room_of_a_refused_report_goes_to_the_next_one(self):
        self.included = set(range(1, 31))  # carried by the block before, signed again on this one by their owners
        self.stage("bb" * 32, {n: 1000 + n for n in range(1, 201)})
        carried = self.block("bb" * 32, 200)
        self.assertEqual(carried, {200} | set(range(31, 31 + ROOM - 1)))
        self.assertEqual(len(self.asked), 1, "one question to Core")

    def test_a_long_run_of_refused_reports_never_empties_the_block(self):
        self.included = set(range(1, 201))
        self.stage("ee" * 32, {n: 1000 + n for n in range(1, 301)})
        self.assertEqual(self.block("ee" * 32, 300), {300} | set(range(201, 201 + ROOM - 1)))
        self.assertLessEqual(len(self.asked), 4)

    def test_two_hundred_waiting_reports_are_in_after_three_blocks(self):
        waiting, carried = {n: 3000 - n for n in range(1, 201)}, set()
        for number in range(3):
            parent = f"{number:02x}" * 32
            with closing(sqlite3.connect(self.batches.database)) as db, db:
                for table in ("batch_members", "batches", "deposits", "assignments", "reports"):
                    db.execute("DELETE FROM compact_gold_" + table)
            self.stage(parent, waiting)  # the last block's reports are signed again too: their owner did not know yet
            carried |= self.block(parent, min(set(waiting) - carried))
            self.included = set(carried)
        self.assertEqual(carried, set(waiting))

    def test_a_block_of_2_mb_takes_three_hundred_reports(self):
        with patch.object(gold_audit_proof, "GOLD_BATCH_REST_BYTES", REST):
            self.stage("ff" * 32, {n: 3000 - n for n in range(1, 501)})
            self.assertGreaterEqual(len(self.block("ff" * 32, 60)), 300)

    def test_few_reports_all_enter_with_one_question_to_core(self):
        self.stage("cc" * 32, {n: 1000 + n for n in range(1, 11)})
        self.assertEqual(self.block("cc" * 32, 4), set(range(1, 11)))
        self.assertEqual(self.asked, [10])

    def test_a_winner_core_refuses_stops_the_block(self):
        self.stage("dd" * 32, {1: 1000, 2: 1000})
        self.settlement.admitted_deposits = lambda *a, **k: [False, True]
        with self.assertRaises(InvalidScope):
            self.block("dd" * 32, 1)


class StagedAtOnce(unittest.TestCase):
    """Bench zero-doublon68 (22 Dec 2026): read row by row, 315 deposits kept the audit thread of a busy node waiting
    for seconds at each new block."""

    def test_the_deposits_come_in_one_row_and_unchanged(self):
        from autonomous_rounds import AutonomousRounds
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "publications.sqlite"
            rounds = SimpleNamespace(service=SimpleNamespace(genesis="ab" * 32, gateway=SimpleNamespace(
                gold_settlement=SimpleNamespace(database=path))), audited_reports=frozenset)
            self.assertIsNone(AutonomousRounds._staged(rounds), "no table: unreadable now, nothing is forgotten")
            soon, now = 1 << 40, 1
            rows = [(f"{i:064x}", f"{i + 7:064x}", bytes([i]) * (3000 + i)) for i in range(5)]
            with closing(sqlite3.connect(path)) as db, db:
                db.execute("CREATE TABLE compact_gold_deposits (genesis,request_id,report_id,proof,deadline,script)")
                self.assertEqual(AutonomousRounds._staged(rounds), [])
                db.executemany("INSERT INTO compact_gold_deposits VALUES (?,?,?,'',?,?)",
                               [("ab" * 32, request, report, soon, script) for request, report, script in rows]
                               + [("cd" * 32, "1", "1", soon, b"x"), ("ab" * 32, "2", "2", now, b"x"),
                                  ("ab" * 32, "3", "3", soon, "text"), ("ab" * 32, "4", "4", soon, None)])
            self.assertEqual(sorted(AutonomousRounds._staged(rounds)), rows)


if __name__ == "__main__":
    unittest.main()
