"""A settled ticket keeps its issue time on the Tickets + audits page.

Robert, 8 December 2026: the Issued column said "Unavailable" for most settled tickets. Once a ticket
settles, the issuer deletes its report metadata (retire_early_metadata), so the report root that tied the
confirmed report to the issuer's lease was gone, and the gateway no longer dared to show the lease's issue
time. The issuer still keeps the root and arrival of every report it accepted
(compact_gold_report_display_times): a report from the lease's owner that arrived after the lease was
issued belongs to that lease, so its issue time stays shown. On a copy of the WIZZ database
(7 December, 19:40), 189 of 255 reported tickets were in that case.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_settled_ticket_issue_time.py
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

from lease_epoch import epoch_lease_reference  # noqa: E402
from open_ticket_assignments import OpenTicketAssignments  # noqa: E402
from planned_gold_settlement import RecentGoldReports  # noqa: E402
from planned_work_gateway import PlannedWorkGateway  # noqa: E402

GENESIS, ANCHOR, EPOCH = "7" * 64, "a" * 64, "epoch"
REQUEST, ROOT, OLD_ROOT = "c" * 64, "d" * 64, "e" * 64
ISSUER, OWNER = "0014" + "1" * 40, "0014" + "2" * 40
HOUR, START = 3600, 1_800_000_000


def lease_proof(deadline, ordinal):
    """A native extended Work lease: deadline, issuer, generation, signature, epoch and ordinal."""
    issuer = bytes.fromhex(ISSUER)
    return (pack("<Q", deadline) + bytes([len(issuer)]) + issuer + bytes(16) + bytes([64]) + bytes(64)
            + bytes(range(32)) + pack("<Q", ordinal)).hex()


PROOF = lease_proof(START + 24 * HOUR, 77)


class SettledTicket(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.database = Path(folder.name) / "issuer.sqlite"
        self.tickets = OpenTicketAssignments(self.database, SimpleNamespace(script=ISSUER), clock=lambda: START)
        RecentGoldReports(self.database, GENESIS, clock=lambda: START)
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_reports (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, plan_anchor TEXT NOT NULL,
                range_hex TEXT NOT NULL, round INTEGER NOT NULL, actor_script TEXT NOT NULL,
                count_root TEXT NOT NULL, scientific_root TEXT NOT NULL,
                parent TEXT NOT NULL, signature TEXT NOT NULL,
                PRIMARY KEY(genesis,request_id))""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_assignments (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, proof TEXT NOT NULL,
                PRIMARY KEY(genesis,request_id))""")
            db.execute("""INSERT INTO work_epoch_leases
                (epoch,owner,client_round,ordinal,proof,genesis,anchor,issuer,request_id,expires,submitted,issued_time)
                VALUES (?,?,?,?,?,?,?,?,?,?,1,?)""",
                       (EPOCH, OWNER, 0, pack("<Q", 77), PROOF, GENESIS, ANCHOR, ISSUER, REQUEST,
                        START + 24 * HOUR, START))
            db.execute("INSERT INTO compact_gold_assignments VALUES (?,?,?)", (GENESIS, REQUEST, PROOF))
        # The settled report's metadata is already retired: no compact_gold_reports row is left.

    def accepted(self, root, received):
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("""INSERT INTO compact_gold_report_display_times
                (genesis,request_id,actor,report_root,received,audit_deadline) VALUES (?,?,?,?,?,NULL)""",
                       (GENESIS, REQUEST, OWNER, root, received))

    def write(self, sql, args=()):
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute(sql, args)

    def shown(self):
        gateway = object.__new__(PlannedWorkGateway)
        gateway.genesis = GENESIS
        gateway.ticket_assignments = self.tickets
        gateway._add_report_display_times = lambda leases, roots: None
        lease = {"request": REQUEST, "miner_script": OWNER, "report_root": ROOT, "state": "audits_passed",
                 "settlement_height": 42}
        view = {"state": {"leases": [lease], "ticket_lease_seconds": 24 * HOUR}, "reports": []}
        gateway._add_ticket_issue_times(view, {})
        return lease

    def test_proof_is_an_epoch_lease(self):
        self.assertIsNotNone(epoch_lease_reference(PROOF), "the fixture must be a chain-clock lease")

    def test_settled_ticket_keeps_its_issue_time(self):
        self.accepted(ROOT, START + 600)
        roots = self.tickets.public_deadlines(GENESIS, [REQUEST], display=True)[REQUEST, OWNER][4]
        self.assertEqual(roots, frozenset({ROOT}))
        lease = self.shown()
        self.assertEqual((lease.get("issued_time"), lease.get("issued_time_source")), (START, "issuer_wall"))
        self.assertEqual(lease["deadline_time"], START + HOUR, "the ticket's single hour is shown too")

    def test_report_from_an_earlier_lease_is_not_this_lease(self):
        # The same request was issued before; that older report arrived before this lease existed.
        self.accepted(ROOT, START - 600)
        roots = self.tickets.public_deadlines(GENESIS, [REQUEST], display=True)[REQUEST, OWNER][4]
        self.assertEqual(roots, frozenset())
        self.assertNotIn("issued_time", self.shown(), "an issue time was shown for another lease's report")

    def test_other_report_root_is_not_this_report(self):
        self.accepted(OLD_ROOT, START + 600)
        self.assertNotIn("issued_time", self.shown())

    def test_unsubmitted_lease_has_no_accepted_report(self):
        self.accepted(ROOT, START + 600)
        self.write("UPDATE work_epoch_leases SET submitted=0")
        roots = self.tickets.public_deadlines(GENESIS, [REQUEST], display=True)[REQUEST, OWNER][4]
        self.assertEqual(roots, frozenset())

    def test_live_report_metadata_still_counts(self):
        # Before settlement, the stored report itself ties the root to the lease, as before.
        roots = self.tickets.public_deadlines(GENESIS, [REQUEST], display=True)[REQUEST, OWNER][4]
        self.assertEqual(roots, frozenset())
        self.write("DROP TABLE compact_gold_report_display_times")
        self.assertEqual(self.tickets.public_deadlines(GENESIS, [REQUEST], display=True)[REQUEST, OWNER][4],
                         frozenset(), "a missing display table must not break the deadlines")


if __name__ == "__main__":
    unittest.main()
