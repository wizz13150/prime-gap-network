"""AJ3 — four actual requests in the 7 December fixture. No canonical pay from an orphan."""
import json
import sqlite3
import unittest
from unittest.mock import patch

import test_report_without_audit as fixture


class AJ3(unittest.TestCase):
    def test_reorg_only_archives_orphaned_publishers_and_keeps_proof(self):
        uri = "file:m15-aj3?mode=memory&cache=shared"
        connect = sqlite3.connect
        keeper = connect(uri, uri=True)
        self.addCleanup(keeper.close)
        self.assertEqual(keeper.execute("pragma database_list").fetchone()[2], "")
        self.enterContext(patch.object(sqlite3, "connect", lambda _: connect(uri, uri=True)))
        case = fixture.Wizz7December()
        self.addCleanup(case.doCleanups)
        case.setUp()
        rows = case.rows("""SELECT m.request_id,b.height,b.block FROM compact_gold_batch_members m
            JOIN compact_gold_batches b USING(genesis,parent,winner)""")
        lost = [(r, h, block) for r, h, block in rows if case.number(r) in (258, 268, 296, 417)]
        self.assertCountEqual([case.number(r) for r, _, _ in lost], [258, 268, 296, 417])
        active = case.best.copy()
        active_head = case.head
        case.head = dict(active_head, head_hash="bc" * 32)
        case.best[case.head["head_height"]] = case.head["head_hash"]
        for request, height, block in lost:
            self.assertNotEqual(active.get(height), block)
            case.best[height] = block
        leases = lambda: dict(case.rows("SELECT request_id,submitted FROM work_epoch_leases"))
        def expire():
            self.assertEqual(case.tickets.expire_audits(case.gateway, case.head, case.fixture["anchor"]), [])
        expire()
        before = leases()
        self.assertTrue(all(before[r] == 1 for r, _, _ in lost))
        case.best = active
        case.head = active_head
        expire()
        after = leases()
        self.assertTrue(all(after[r] != 1 for r, _, _ in lost), [(after[r], h) for r, h, _ in lost])
        evidence = lambda: dict(case.rows("SELECT request_id,evidence FROM expired_gold_reports"))
        archived = evidence()
        for request, _, _ in lost:
            record = json.loads(archived[request])
            self.assertEqual(record["reason"], "report_without_audit")
            self.assertTrue(record["submitted"][5].endswith("17b5f0"))
            self.assertNotIn(request, case.audited)
        expire()
        self.assertEqual(evidence(), archived)
