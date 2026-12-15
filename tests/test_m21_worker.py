"""M21. The request names a range, not a particular retained calculation."""
from dataclasses import replace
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


class OtherInclusion(unittest.TestCase):
    def setUp(self):
        self.fx = rebind.RetainedReport()
        self.addCleanup(self.fx.doCleanups)
        self.fx.setUp()
        self.fx.f.now = self.fx.old.deadline
        self.path, _, self.local = next(self.fx.handoff._active())
        reader = object.__new__(exp.LightWorkClient)
        reader.genesis = exp.CHAIN
        reader._exchange = lambda *a: self.current
        self.fx.pub.client.observe_compact_report = reader.observe_compact_report
        self.fx.pub.client.settled_compact_report = reader.settled_compact_report

    def record(self, report, head=exp.FORK):
        inclusion = dict(count_root=report.count_root, scientific_root=report.scientific_root,
                         owner=report.owner, range=str(report.range_number), round=report.round_index,
                         anchor=exp.ANCHOR, parent=exp.PARENT, block=exp.BLOCK, height=441,
                         signature=exp.sign(report.owner, report.challenge(exp.PARENT)), position=0,
                         path=[], commitment=report.batch_root(owned=True),
                         seed=dict(block=head, material="77" * 32))
        return dict(ready=True, head_hash=head, head_height=442, request_id=report.request,
                    confirmed_report=None, inclusion=inclusion)

    def test_inclusion_alone_cannot_retire_a_copy_or_hide_a_reorg(self):
        before = self.path.read_bytes()
        for other in (replace(self.local, owner=exp.BOB), replace(self.local, count_root="ab" * 32)):
            self.current = self.record(other)
            self.assertEqual(list(self.fx.handoff._inspect(exp.FORK, rebind=True)), [])
            self.assertEqual(self.path.read_bytes(), before)
            self.assertFalse(self.path.with_suffix(".inclusion").exists())
        self.fx.pub.client.stage_compact_report.assert_not_called()
        self.current = self.record(self.local, "99" * 32)
        planned, = self.fx.handoff._inspect(self.current["head_hash"], rebind=True)
        self.assertEqual(planned[2:], (self.local, self.current["inclusion"]))

    def test_malformed_competing_leaf_is_still_an_error(self):
        for change in (dict(owner="x"), dict(anchor=exp.PARENT), dict(path=["12" * 32]),
                       dict(range="1"), dict(height=443), dict(count_root="ab" * 32), dict(signature="")):
            with self.subTest(change=change):
                self.current = self.record(replace(self.local, owner=exp.BOB))
                self.current["inclusion"].update(change)
                with self.assertRaises(worker.WorkConnectionError):
                    list(self.fx.handoff._inspect(exp.FORK, rebind=True))
