"""H440: a former self-reservation must not veto an unrelated Gold before batch creation."""
import unittest
from unittest.mock import Mock, patch

import test_expired_self_reports as exp
import test_gold_before_stage as gold
import compact_audit_worker as audit
from light_work_client import WorkConnectionError, WorkHeadChanged, WorkServiceUnavailable
from receipt_budget_contract import real_receipt_request
from report_commitment import canonical_bytes, seal_report


class RetainedReport(unittest.TestCase):
    def setUp(self):
        self.f = f = exp.Expiry()
        f.setUp()
        f.g.window = [1466, 1478]
        self.addCleanup(f.doCleanups)
        self.pub = p = gold.GoldBeforeStage()
        p.setUp()
        self.addCleanup(p.doCleanups)
        self.enterContext(patch.object(audit, "time", side_effect=lambda: f.now))
        self.old = exp.reservation(1466)
        self.win = exp.reservation(1478, issued=exp.ISSUE + exp.HOUR - 30)
        self.old_path = audit.compact_report_path(p.root, self.old.request)
        self.old_path.parent.mkdir(exist_ok=True)
        self.retain(self.old, self.old_path)
        p.work.update(genesis=exp.CHAIN, miner_script=exp.ALICE, range=self.win.range,
                      request_id=self.win.request, assigned_ticket=self.win.lease_wire())
        p.sealed = seal_report(p.computed, p.work)
        p.source.write_bytes(canonical_bytes(p.sealed))
        p.catalogue()
        p.builder.return_value = p.evidence
        p.miner.script = exp.ALICE
        p.miner.sign = lambda msg: exp.sign(exp.ALICE, msg)
        p.miner.verify = exp.verify
        p.miner.count_proof_helper = "offline"
        count = self.enterContext(patch.object(gold.cycle.EarlyGoldCountProof, "create")).return_value
        count.count_root = "44" * 32
        count.pending_state.return_value = dict(count_root=count.count_root)

        # Real SQLite batch, inclusion and staging. Only the Core, native proofs and transport are simulated.
        client = p.client
        client.genesis = exp.CHAIN
        client.gold_followup_head = exp.PARENT
        client.status.return_value.update(head_hash=exp.PARENT)
        client.preferred_gateway = ("offline",)
        client.collect_compact_receipts = Mock(return_value=([], client.preferred_gateway),
                                                 side_effect=real_receipt_request)
        client.submit_planned_gold.return_value.update(request_id=self.win.request)
        self.batch = f.settlement.batches
        rpc = f.g._call
        f.g._call = lambda method, args: (dict(state=dict(bestblockhash=f.g.tip), audits=[])
                                          if method == "getpgnworkview" and args[0] == "audits" else rpc(method, args))
        f.g.gold_audit_anchor_recovery_at = lambda head: True
        client.observe_compact_report = Mock(side_effect=lambda head, r, **kw: self.batch.inclusion(
            dict(head_hash=head, request_id=r.request)))
        client.stage_compact_report.side_effect = self.stage
        client.planned_gold_batch.side_effect = lambda head, r: self.batch.prepare(
            dict(head_hash=head, request_id=r.request))
        self.handoff = audit.CompactAuditHandoff(p.miner, None, exp.verify, Mock())

    def retain(self, piece, path):
        data = self.f.payload(piece)
        path.write_bytes(canonical_bytes(dict(
            genesis=exp.CHAIN, owner=exp.ALICE, request=piece.request, range=piece.range, round=0,
            anchor=exp.ANCHOR, staged_parent=exp.PARENT, count_root=data["count_root"],
            scientific_root=data["scientific_root"], assigned_ticket=piece.lease_wire())) + b"\n")

    def stage(self, anchor, head, r, signature):
        try:
            return self.f.settlement.stage_report(dict(anchor=anchor, head_hash=head, actor_script=r.owner,
                round=r.round_index, count_root=r.count_root, scientific_root=r.scientific_root,
                assigned_ticket=r.assigned_ticket, signature=signature))
        except exp.InvalidScope as error:
            raise WorkConnectionError(str(error)).at(("offline", 0, None), "/v1/planned-report", 400) from error

    def publish(self):
        p = self.pub
        return p.miner.publish_compact(exp.ANCHOR, 0, p.work, p.sealed["report_root"],
                                       builder="offline", audit_handoff=self.handoff)

    def test_expired_report_still_on_disk_does_not_block_the_next_gold(self):
        self.f.stage(self.old)
        self.f.now = self.old.deadline
        self.f.service.window()
        self.assertEqual(self.f.archive()[0][0], self.old.lease_wire())
        before = self.old_path.read_bytes()
        with self.assertRaisesRegex(exp.InvalidScope, "This reservation expired"):
            self.f.stage(self.old)
        self.assertTrue(self.publish()["accepted"])
        self.assertEqual(self.old_path.read_bytes(), before)
        self.pub.client.stage_compact_report.assert_called_once()
        self.pub.client.submit_planned_gold.assert_called_once()
        self.assertEqual(self.f.db.execute("SELECT request_id FROM compact_gold_batch_members").fetchall(),
                         [(self.win.request,)])

    def test_one_second_before_e_the_old_report_is_still_in_the_batch(self):
        self.f.now = self.old.deadline - 1
        self.assertTrue(self.publish()["accepted"])
        members = self.f.db.execute("SELECT request_id FROM compact_gold_batch_members").fetchall()
        self.assertCountEqual(members, [(self.win.request,), (self.old.request,)])

    def test_gateway_reaches_e_during_rebind(self):
        self.f.now = self.old.deadline - 1

        def in_flight(anchor, head, r, signature):
            if r.request == self.old.request:
                self.f.now += 1
            return self.stage(anchor, head, r, signature)

        self.pub.client.stage_compact_report.side_effect = in_flight
        self.assertTrue(self.publish()["accepted"])
        self.assertEqual(self.f.now, self.old.deadline)
        self.handoff.status.assert_called_once()
        self.assertTrue(self.old_path.exists())
        self.assertEqual(self.f.db.execute("SELECT request_id FROM compact_gold_reports").fetchall(),
                         [(self.win.request,)])

    def test_an_obsolete_observation_cannot_stage_even_if_the_same_head_returns(self):
        self.f.now = self.old.deadline - 1
        self.handoff.autonomous = object()
        self.handoff._head_moved(exp.PARENT)
        self.assertTrue(self.handoff._begin_take())
        observe = self.pub.client.observe_compact_report
        original = observe.side_effect
        before = self.old_path.read_bytes()

        def move_during_read(*args, **kwargs):
            result = original(*args, **kwargs)
            self.handoff._head_moved("de" * 32)
            self.handoff._head_moved(exp.PARENT)
            return result

        observe.side_effect = move_during_read
        self.handoff.rebind_held_reports(lambda: False)
        self.pub.client.stage_compact_report.assert_not_called()
        self.assertEqual(self.old_path.read_bytes(), before)
        observe.side_effect = original
        self.handoff.rebind_held_reports(lambda: False)
        self.pub.client.stage_compact_report.assert_called_once()

    def test_interrupted_observation_is_retried_even_if_the_card_was_released_briefly(self):
        self.f.now = self.old.deadline - 1
        self.handoff.autonomous = object()
        self.handoff._head_moved(exp.PARENT)
        self.assertTrue(self.handoff._begin_take())
        observe = self.pub.client.observe_compact_report
        original = observe.side_effect

        def release_during_read(*args, **kwargs):
            result = original(*args, **kwargs)
            self.handoff._lookup_found_nothing(())
            return result

        observe.side_effect = release_during_read
        self.handoff.rebind_held_reports(lambda: False)
        self.pub.client.stage_compact_report.assert_not_called()
        observe.side_effect = original
        self.assertTrue(self.handoff._begin_take())
        self.handoff.rebind_held_reports(lambda: False)
        self.pub.client.stage_compact_report.assert_called_once()

    def test_held_audit_retries_503_on_same_head_before_expiry(self):
        self.f.now = self.old.deadline - 1
        self.handoff.autonomous = object()
        self.handoff._head_moved(exp.PARENT)
        self.assertTrue(self.handoff._begin_take())
        send = self.pub.client.stage_compact_report
        send.side_effect = WorkServiceUnavailable("not admitted", http_status=503).at(
            ("offline", 0, None), "/v1/planned-report", 503)
        self.handoff.replay_pending_replies(lambda: False)
        self.assertEqual(send.call_count, 1)
        send.side_effect = self.stage
        self.handoff.replay_pending_replies(lambda: False)
        self.assertEqual(send.call_count, 2)
        self.assertTrue(self.batch.inclusion(dict(head_hash=exp.PARENT, request_id=self.old.request))["staged_here"])
        self.handoff.replay_pending_replies(lambda: False)
        self.assertEqual(send.call_count, 2)

    def test_refused_rebind_kept_for_next_scan_and_does_not_veto_winner(self):
        self.f.now = self.old.deadline - 1

        def refused(anchor, head, r, signature):
            if r.request == self.old.request:
                raise WorkServiceUnavailable("not admitted", http_status=503).at(
                    ("offline", 0, None), "/v1/planned-report", 503)
            return self.stage(anchor, head, r, signature)

        self.pub.client.stage_compact_report.side_effect = refused
        self.assertTrue(self.publish()["accepted"])
        self.handoff.status.assert_called_once()
        self.pub.client.stage_compact_report.side_effect = self.stage
        self.handoff.prepare_batch(exp.PARENT, self.win.request)
        self.assertEqual(self.pub.client.stage_compact_report.call_args.args[2].request, self.old.request)
        self.assertTrue(self.batch.inclusion(dict(head_hash=exp.PARENT, request_id=self.old.request))["staged_here"])

    def test_expired_but_included_report_still_reaches_audit_after_reorganisation(self):
        self.f.now = self.old.deadline + 1
        observe = self.pub.client.observe_compact_report
        observe.side_effect = None
        observe.return_value = dict(inclusion=None, staged_here=False)
        self.assertEqual(list(self.handoff._inspect(exp.PARENT, rebind=True)), [])
        inclusion = dict(block=exp.BLOCK, seed=dict(block=exp.FORK))
        observe.return_value = dict(inclusion=inclusion, staged_here=False)
        planned = list(self.handoff._inspect(exp.FORK, rebind=True))
        self.assertEqual([(r.request, inc) for _, _, r, inc in planned], [(self.old.request, inclusion)])
        self.pub.client.stage_compact_report.assert_not_called()

    def test_past_its_hour_only_an_audited_report_is_signed_again(self):
        self.f.now = self.old.deadline + 1
        observe, send = self.pub.client.observe_compact_report, self.pub.client.stage_compact_report
        observe.side_effect, send.side_effect = None, None
        for answer in ({}, dict(audited=False)):  # a node of the version before says nothing
            observe.return_value = dict(inclusion=None, staged_here=False, **answer)
            self.assertEqual(list(self.handoff._inspect(exp.BLOCK, rebind=True)), [])
        send.assert_not_called()
        observe.return_value = dict(inclusion=None, staged_here=False, audited=True)
        self.assertEqual(list(self.handoff._inspect(exp.BLOCK, rebind=True)), [])
        self.assertEqual([(c.args[1], c.args[2].request) for c in send.call_args_list], [(exp.BLOCK, self.old.request)])

    def test_head_change_or_disconnection_still_propagates(self):
        for error in (WorkHeadChanged("tip moved"), WorkServiceUnavailable("disconnected")):
            with self.subTest(error=type(error)):
                self.pub.client.stage_compact_report.side_effect = error
                with self.assertRaises(type(error)):
                    self.handoff.prepare_batch(exp.PARENT, self.win.request)
        self.pub.client.planned_gold_batch.assert_not_called()

    def test_winners_own_reservation_must_always_be_admitted(self):
        self.f.now = self.win.deadline
        self.pub.client.settled_compact_report = Mock(return_value=None)
        with self.assertRaisesRegex(WorkConnectionError, "This reservation expired"):
            self.publish()
        self.pub.client.planned_gold_batch.assert_not_called()
        self.pub.client.submit_planned_gold.assert_not_called()
