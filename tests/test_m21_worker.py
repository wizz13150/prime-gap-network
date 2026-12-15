"""M21. The request names a range, not a particular retained calculation."""
from hashlib import sha256
import unittest

import compact_audit_worker as worker
import test_audit_cold as cold
import test_compact_gold_expired_rebind as rebind
import test_expired_self_reports as exp
from incident_gold_rosettes import RosetteFlow
from report_commitment import canonical_bytes


class StageAcknowledgement(unittest.TestCase):
    def setUp(self):
        self.fx = rebind.RetainedReport()
        self.addCleanup(self.fx.doCleanups)
        self.fx.setUp()
        self.fx.pub.client.observe_compact_report.side_effect = lambda *a, **k: dict(inclusion=None)
        self.path = self.fx.old_path

    def inspect(self, stage):
        self.fx.pub.client.stage_compact_report.side_effect = stage
        self.assertEqual(list(self.fx.handoff._inspect(exp.FORK, rebind=True)), [])
        self.fx.pub.client.stage_compact_report.assert_called_once()

    def test_move_parent_if_same_generation_was_rebound(self):
        self.inspect(lambda *a: {})
        self.assertEqual(worker.read_state(self.path)["staged_parent"], exp.FORK)

    def test_rebind_cannot_erase_changes_or_recreate_retired_copy(self):
        updated = dict(worker.read_state(self.path), ticket_hour_ends=self.fx.old.deadline)
        self.inspect(lambda *a: self.path.write_bytes(canonical_bytes(updated)))
        self.assertEqual(worker.read_state(self.path), updated)
        self.fx.pub.client.stage_compact_report.reset_mock()
        self.inspect(lambda *a: self.path.unlink())
        self.assertFalse(self.path.exists())


class ExpiredArchive(unittest.TestCase):
    def test_only_exact_previous_lease_reaches_draw_across_restarts(self):
        fx = cold.ResumeCold()
        self.addCleanup(fx.doCleanups)
        fx.setUp()
        suffix = ".expired-" + sha256(b"previous").hexdigest()
        valid = fx.store(1, "previous", suffix)
        other = fx.store(0, "wrong", suffix)
        for _ in range(2):
            self.assertEqual(fx.visit(), ["previous"])
        self.assertTrue(valid.is_file() and other.is_file())
        self.assertFalse(fx.errors)


class RosetteRetention(RosetteFlow):
    def test_retry_and_success_preserve_calculation_for_reopening(self):
        before = self.detail.read_bytes()
        self.idle()
        self.assertTrue(self.prepared.is_file())
        self.assertEqual(self.detail.read_bytes(), before)
        self.down = False
        self.idle()
        self.assertFalse(self.prepared.exists())
        self.assertEqual(self.block(), self.raw)
        self.assertEqual(self.detail.read_bytes(), before)
