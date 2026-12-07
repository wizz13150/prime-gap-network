"""No report outlives its hour without a way to finish: its ticket goes to another miner.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_report_hour_is_absolute.py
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
for extra in os.environ.get("PGN_GOLD_EXTRA", "").split(os.pathsep):
    if extra:
        sys.path.append(extra)

from compact_audit_relay import CompactAuditRelay  # noqa: E402
from early_gold_challenges import ChallengeStore  # noqa: E402
from horizon_core_rpc import CoreRpcError  # noqa: E402
from light_gateway import LightGateway  # noqa: E402
from open_ticket_assignments import OpenTicketAssignments  # noqa: E402
from planned_gold_settlement import PlannedGoldSettlement  # noqa: E402

GENESIS, TIP, SEED, REQUEST, REPORT = "7" * 64, "a" * 64, "b" * 64, "c" * 64, "d" * 64
ISSUER, OWNER = "0014" + "1" * 40, "0014" + "2" * 40
HOUR, START = 3600, 1_800_000_000
PROOF = (b"\0" * 60 + pack("<Q", 77)).hex()


class ReportHourTest(unittest.TestCase):
    def prepare(self, receipt, seed):
        """One delivered report whose audits were drawn from the block `seed`."""
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.database = Path(folder.name) / "publications.sqlite"
        self.now = START
        self.seed = seed
        gateway = self.gateway = object.__new__(LightGateway)
        gateway.genesis, gateway.archive_free_gold = GENESIS, True
        gateway.rpc = SimpleNamespace(call=self.core)
        gateway._ready_head = lambda *args: self.head
        gateway.gold_lease_epoch_at = lambda head: None
        self.head = {"genesis": GENESIS, "head_hash": TIP, "head_height": 90, "ready": True}
        self.tickets = OpenTicketAssignments(self.database, SimpleNamespace(script=ISSUER), clock=lambda: self.now)
        gateway.gold_settlement = PlannedGoldSettlement(gateway, self.database)
        ChallengeStore(self.database)
        CompactAuditRelay(gateway, gateway.gold_settlement, self.database)
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("""INSERT INTO work_epoch_leases (epoch,owner,client_round,ordinal,proof,genesis,anchor,issuer,
                request_id,expires,submitted,issued_time) VALUES ('epoch',?,1,?,?,?,?,?,?,?,1,?)""",
                       (OWNER, pack("<Q", 77), PROOF, GENESIS, GENESIS, ISSUER, REQUEST, START + 24 * HOUR, START))
            db.execute("""INSERT INTO challenges (chain,request,head,owner,challenger,nonce,report,pledge,receipt,
                verified_auditors,audit_deadline) VALUES (?,?,?,?,?,?,?,?,?,?,?)""",
                       (GENESIS, REQUEST, SEED, OWNER, ISSUER, "f" * 64, REPORT, "p", receipt,
                        "[]" if receipt else None, START + HOUR))

    def core(self, method, arguments=None):
        if method == "getpgnauditstate":
            return []
        self.assertEqual((method, arguments), ("getblockheader", [SEED]))
        if isinstance(self.seed, Exception):
            raise self.seed
        return {"hash": SEED, "confirmations": self.seed}

    def expire(self, after):
        self.now = START + after
        return self.tickets.expire_audits(self.gateway, self.head, GENESIS)

    def read(self, sql):
        with closing(sqlite3.connect(self.database)) as db:
            return db.execute(sql).fetchone()[0]

    def assert_given_back(self):
        self.assertEqual(self.read("SELECT count(*) FROM challenges"), 0)
        self.assertEqual(self.read("SELECT count(*) FROM expired_gold_reports"), 1)
        self.assertEqual(self.read("SELECT submitted FROM work_epoch_leases"), 0)

    def test_report_without_its_audits(self):
        self.prepare(None, 3)
        self.assertEqual(self.expire(HOUR - 1), [])
        self.assertEqual(self.expire(HOUR), [REQUEST])
        self.assert_given_back()

    def test_verified_report_waits_for_its_block(self):
        self.prepare(b"receipt", 3)
        self.assertEqual(self.expire(48 * HOUR), [], "finished work was thrown away")
        self.assertEqual(self.read("SELECT receipt FROM challenges"), b"receipt")

    def test_verified_report_of_a_dropped_block(self):
        for seed in (-1, 0, CoreRpcError(-5, "Block not found")):
            with self.subTest(seed=str(seed)):
                self.prepare(b"receipt", seed)
                self.assertEqual(self.expire(HOUR - 1), [])
                self.assertEqual(self.read("SELECT receipt FROM challenges"), b"receipt")
                self.assertEqual(self.expire(HOUR), [REQUEST], "no block can take this report, and nobody gets its ticket")
                self.assert_given_back()

    def test_core_that_does_not_answer_drops_nothing(self):
        self.prepare(b"receipt", ConnectionError("Core is restarting"))
        self.assertEqual(self.expire(HOUR), [])
        self.assertEqual(self.read("SELECT receipt FROM challenges"), b"receipt")


if __name__ == "__main__":
    unittest.main()
