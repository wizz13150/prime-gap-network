"""The whole audit without the miner, on the native engine's own files: deposit, answers, receipt."""
import json
import sqlite3
import unittest
from contextlib import closing
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import gap_witness
import test_autonomous_audits as m
import test_m20_autonomous as base
import witness_curve
from autonomous_native import NativeAutonomousWorker, autonomous_auditor, autonomous_reports
from test_autonomous_witness_proto import digest


def searched(lower, upper):
    """The gaps a search retains: the same list for the whole ticket and for one centile of it."""
    return [(lower + 1 + 2 * i, 900 + 2 * ((lower + i) % 50)) for i in range((lower // 2) % 4)]


def centile(start, end, index):
    lower, upper = gap_witness.centile_bounds(start, end, index)
    return gap_witness.trace(lower, upper, searched(lower, upper))


def write_index(folder, gaps):
    folder.mkdir(parents=True, exist_ok=True)
    with closing(sqlite3.connect(folder / gap_witness.INDEX)) as db, db:
        db.execute("CREATE TABLE IF NOT EXISTS gaps(lo BLOB PRIMARY KEY,hi BLOB,gap INTEGER,seq INTEGER,bin INTEGER,"
                   "visible INTEGER,count_ok INTEGER,detail_ok INTEGER)")
        for lo, gap in gaps:
            db.execute("INSERT OR IGNORE INTO gaps VALUES(?,?,?,0,0,1,1,1)",
                       (lo.to_bytes(16, "big"), (lo + gap).to_bytes(16, "big"), gap))


class NativeBlockAudit(base.BlockAuditTests):
    """The scenarios of M20 again, with the engine's files in place of the reference computation."""

    @classmethod
    def setUpClass(cls):
        with patch.object(m, "compute_centile", centile), patch.object(m, "key", witness_curve):
            super().setUpClass()

    def setUp(self):
        self.enterContext(patch.object(m, "compute_centile", centile))
        self.enterContext(patch.object(m, "key", witness_curve))
        super().setUp()
        self.native = []

    def draw(self, p):
        return dict(super().draw(p), target_numerator="55", target_denominator="2")

    def miner(self, actor):
        worker = super().miner(actor)
        state = worker.cycle.outbox.root

        def run_jobs(jobs):
            reports = []
            for job in jobs:
                start, end = int(job["start"]), int(job["end"])
                gaps = searched(start, end)
                write_index(state / "tickets" / job["ticket_id"], gaps)
                body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", start=str(start), end=str(end),
                            positions=str(end - start), ticket_id=job["ticket_id"],
                            policy_sha256=job["threshold_policy"]["sha256"],
                            counts=[str(len(gaps))] + ["0"] * 99, best=[])
                reports.append(dict(body=body, sha256=digest(body), network_accepted=False))
                self.native.append(job["ticket_id"])
            self.calls.extend((int(job["start"]), int(job["end"])) for job in jobs)
            return reports

        worker.run_jobs = run_jobs
        worker.autonomous = NativeAutonomousWorker(state)
        return worker

    def test_incorrect_calculation_never_marks_a_slot_as_done(self):
        """A witness that differs from the deposit answers nothing: the slot stays free for another auditor."""
        worker = self.miner(m.A)
        a, *_ = self.jobs(worker, 3)
        with patch("gap_witness.trace", side_effect=lambda lo, hi, gaps: (len(gaps), bytes(32))):
            self.assertFalse(worker.compute(a))
        self.assertFalse(self.service.autonomous.answers)
        self.assertTrue(worker.compute(a), self.events)


class Wiring(unittest.TestCase):
    def test_nothing_changes_on_a_chain_without_these_audits(self):
        import gold_chain_rules as rules
        for chain, _ in rules.RULE_TABLE:
            self.assertEqual(autonomous_reports(chain, "unused"), {})
            self.assertIsNone(autonomous_auditor(chain, "unused"))

    def test_an_unbounded_interval_is_refused(self):
        worker = NativeAutonomousWorker("unused")
        self.assertTrue(worker.accepts_interval(1, 10**20, 10**20 + 25 * 10**13))
        for start, end in ((10**20, 10**20), (10**20, 10**21), (0, 5), (-5, 5)):
            self.assertFalse(worker.accepts_interval(1, start, end))


if __name__ == "__main__":
    unittest.main()
