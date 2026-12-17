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
        """Another result is kept as a failed audit. Its author is not asked again; another auditor settles it."""
        worker = self.miner(m.A)
        a, *_ = self.jobs(worker, 3)
        report = a.job.draw.report
        scope = report.request, report.owner, report.identity[::-1].hex()
        with patch("gap_witness.trace", side_effect=lambda lo, hi, gaps: (len(gaps), bytes(32))):
            self.assertTrue(worker.compute(a), self.events)
        self.assertIn("Audit failed: this search differs from the miner's deposit", self.events)
        rounds = self.service.autonomous
        self.assertFalse(rounds.answers)
        self.assertIn("failed", [job["state"] for job in rounds.audit_jobs(*scope, [])])
        again = worker.open_audit_round(self.head()["head_hash"])
        self.assertNotIn(a.job.placed.subject, {task.job.placed.subject for task in again})
        other = self.miner(m.B)
        tasks = [t for t in other.open_audit_round(self.head()["head_hash"]) if t.job == a.job]
        self.assertEqual([t.slot for t in tasks], [0, 1])
        for task in tasks:
            self.assertTrue(other.compute(task), self.events)
        self.assertTrue(self.service.collect())

    def test_the_table_is_read_from_the_blocks(self):
        """Any node shows each report, its two audits and a failed one, without a message from its miner."""
        head = self.head
        self.head = lambda: dict(head(), head_hash=m.BLOCK) if self.height == m.HEIGHT else head()
        self.restart()
        rounds = self.service.autonomous
        self.height = m.HEIGHT  # the block has just arrived: no beacon yet
        draw = self.draw
        self.draw = lambda p: (draw(p) if self.height > m.HEIGHT else
                               {k: v for k, v in m.draw_for(p).items() if k not in ("beacon", "seed", "window")})
        self.service.step()
        tip = self.head()["head_hash"]
        members = [p for p in self.placed.values() if p.path]
        self.assertEqual(len(rounds.members_for_display(tip)), len(members))
        self.assertFalse(rounds.jobs)
        self.assertFalse(rounds.incomplete)
        self.height, self.n = m.HEIGHT + 1, self.n + 1
        worker = self.miner(m.A)
        a, b, _ = self.jobs(worker, 3)
        tip, report = self.head()["head_hash"], a.job.draw.report
        (number, owner, root, block, height, _), hour = rounds.members_for_display(tip)[
            members[0].deposit.report.request, members[0].deposit.report.owner]
        self.assertEqual((owner, block, height), (members[0].deposit.report.owner, m.BLOCK, m.HEIGHT))
        self.assertEqual(hour, m.ISSUED + 3600)
        self.assertEqual(rounds.members_for_display("00" * 32), {})
        scope = report.request, report.owner, report.identity[::-1].hex()
        drawn = [dict(slot=0, actor=m.A), dict(slot=1, actor=m.B)]

        def shown():
            return [(job["slot"], job["actor"], job["state"]) for job in rounds.audit_jobs(*scope, drawn)]

        # Alex, 17 Dec 2026: violet is the miner who took the audit, never the chain's draw (B took nothing).
        self.assertEqual(shown(), [(0, m.A, "assigned"), (1, m.A, "assigned")])
        self.assertTrue(worker.compute(a), self.events)
        self.assertEqual(shown(), [(0, m.A, "committed"), (1, m.A, "assigned")])
        with patch("gap_witness.trace", side_effect=lambda lo, hi, gaps: (len(gaps), bytes(32))):
            self.assertTrue(worker.compute(b), self.events)
        self.assertEqual(shown(), [(0, m.A, "committed"), (1, m.A, "failed")])
        self.assertIsNone(rounds.audit_jobs(scope[0], scope[1], "00" * 32, drawn))

    def test_a_false_dispute_is_refused(self):
        from autonomous_rounds import _answer_wire
        from light_gateway import InvalidScope
        worker = self.miner(m.A)
        a, *_ = self.jobs(worker, 3)
        answer = a.job.answer(witness_curve, m.A, a.slot, m.sign)
        for points in (a.job.committed(a.slot), bytes(128), b"\xff" * 128):
            with self.assertRaises(InvalidScope):
                self.service.autonomous.receive(m.A, self.head()["head_hash"], a.job.placed.subject,
                                                _answer_wire(a.job, answer, points))
        self.assertFalse(self.service.autonomous.disputes)

    def test_two_nodes_share_the_answers_of_two_authors(self):
        """Past the bootstrap one author answers one slot only: the second one is often served by another node."""
        from autonomous_rounds import DepositAnswerKind
        from work_relay import STALE
        self.universal = False
        self.enterContext(patch("gold_chain_rules.RULE_TABLE", ((m.CHAIN, m.RULES),)))
        self.rules = m.RULES
        ranked = [m.A, m.B]
        draw = self.draw
        self.draw = lambda p: dict(draw(p), ranked=list(ranked), bootstrap=False, solo=False)
        first = self.service
        first.step()
        worker = self.miner(m.A)
        task = worker.open_audit_round(self.head()["head_hash"])[0]
        self.restart()  # a second node, with nothing but the blocks
        second, sender = self.service, DepositAnswerKind(first.autonomous)
        receiver = DepositAnswerKind(second.autonomous)
        announced = []
        first.autonomous.announce = lambda: announced.append(True)
        self.gateway.open_audits = first
        self.assertTrue(worker.compute(task), self.events)
        self.assertTrue(announced)
        piece, = sender.pieces()
        self.assertIsNone(receiver.verify(piece))  # this node has not read the block yet
        second.step()
        self.assertIs(receiver.verify(piece), True)
        receiver.deliver(piece)
        self.assertEqual(receiver.pieces(), [piece])
        self.assertIs(receiver.verify(piece), True)
        forged = piece.replace(m.A.encode(), m.B.encode())
        self.assertIs(receiver.verify(forged), False)
        self.gateway.open_audits = second
        other = self.miner(m.B)
        rest = [t for t in other.open_audit_round(self.head()["head_hash"]) if t.job == task.job]
        self.assertEqual([t.slot for t in rest], [1 - task.slot])
        self.assertTrue(other.compute(rest[0]), self.events)
        self.assertTrue(second.collect())
        self.assertIn(receiver.verify(piece), (True, STALE))


class Wiring(unittest.TestCase):
    def test_nothing_changes_on_a_chain_without_these_audits(self):
        import gold_chain_rules as rules
        for chain, rule in rules.RULE_TABLE:
            if rule.autonomous_audits_from:
                continue  # the 16 and 17 December testnets (1b003fb5, 551f12d3), the only ones with these audits
            self.assertEqual(autonomous_reports(chain, "unused"), {})
            self.assertIsNone(autonomous_auditor(chain, "unused"))

    def test_an_unbounded_interval_is_refused(self):
        worker = NativeAutonomousWorker("unused")
        self.assertTrue(worker.accepts_interval(1, 10**20, 10**20 + 25 * 10**13))
        for start, end in ((10**20, 10**20), (10**20, 10**21), (0, 5), (-5, 5)):
            self.assertFalse(worker.accepts_interval(1, start, end))


if __name__ == "__main__":
    unittest.main()
