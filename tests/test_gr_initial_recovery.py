"""H440. A peer placed the report while the first Gold handoff was interrupted."""
import json
import threading
import unittest
from unittest.mock import patch

import test_gold_production_cycle as m
from light_ticket_cycle import compact_report_path


class FirstClaim(unittest.TestCase):
    def interrupt(self, ticket=1354):
        x = self.flow = m.ProductionCycle()
        x.setUp()
        self.addCleanup(x.doCleanups)
        x.expire()
        handoff = self.handoff = x.fixture.handoff
        with patch.object(handoff, "prepare_batch", side_effect=m.h440.WorkConnectionError("H440")):
            with self.assertRaises(m.h440.WorkConnectionError):
                x.produce(ticket - 1)
        f, p = x.f, x.p
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()
        self.journal, = (p.root / "gold-followups").glob("*.json")
        self.original = self.journal.read_bytes()
        self.request = json.loads(self.original)["request"]
        self.current = compact_report_path(p.root, self.request)
        self.report = x.core.reports[self.request]
        self.assertEqual(self.report.range_number, ticket - 1)
        f.g.window.append(1475)
        other = f.stage(m.exp.reservation(1475, m.exp.BOB, issued=f.now))
        group = f.batch(other)
        with f.db:
            f.settlement.batches.accept(f.db, (m.exp.CHAIN, m.exp.PARENT, other.request),
                                        group, m.exp.BLOCK, 441)
        x.core.blocks.append(m.exp.BLOCK)
        f.g.roots[m.exp.BLOCK] = group
        f.g.tip = m.exp.BLOCK
        self.assertTrue(f.settlement.batches.has_canonical(self.request, x.core.head()))
        p.client.gold_followup_head = f.g.tip
        return f, p

    def resume(self, lock=None, **kw):
        return self.flow.p.miner.publish_audited_gold_followup(
            "offline", publication_lock=lock or threading.Lock(), audit_handoff=self.handoff, **kw)

    def test_1354_interrupted_first_claim_is_recovered_from_the_journal(self):
        f, p = self.interrupt()
        f.now += m.exp.HOUR - 934
        saved = json.loads(self.current.read_bytes())
        result = self.resume()
        self.assertTrue(result and result["accepted"])
        self.assertEqual(result["height"], 442)
        self.assertEqual(self.flow.core.claims[1353][0], self.report)
        self.assertEqual(self.journal.read_bytes(), self.original)
        self.assertEqual(json.loads(self.current.read_bytes())["assigned_ticket"], saved["assigned_ticket"])
        p.client.submit_planned_gold.assert_called_once()
        # Native selection drops the winning range. This double supplies
        # self_reservation_window separately from self_admitted.
        built = p.builder.call_count
        f.g.window.remove(1353)
        p.client.gold_followup_head = f.g.tip
        self.assertIsNone(self.resume())
        self.assertEqual(p.builder.call_count, built)
        p.client.submit_planned_gold.assert_called_once()

    def test_no_retry_if_gateway_does_not_authorize_an_initial_claim(self):
        f, p = self.interrupt()
        def older_gateway(*args):
            staged = self.flow.stage(*args)
            self.assertTrue(staged.pop("initial_gold_retry"))
            return staged
        p.client.stage_compact_report.side_effect = older_gateway
        self.assertIsNone(self.resume())
        self.assertIsNone(self.resume())
        self.assertEqual(p.client.stage_compact_report.call_count, 2)
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_expiry_during_certification_never_starts_another_attempt(self):
        f, p = self.interrupt()
        lock = threading.Lock()
        def expire(*args):
            self.assertFalse(lock.locked())
            f.now += m.exp.HOUR
            return p.builder.return_value
        p.builder.side_effect = expire
        self.assertIsNone(self.resume(lock))
        self.assertEqual(p.client.stage_compact_report.call_count, 2)
        p.client.planned_gold_batch.assert_not_called()
        self.assertEqual(self.journal.read_bytes(), self.original)
        p.client.submit_planned_gold.assert_not_called()

    def test_audit_set_aside_while_building_is_not_resurrected(self):
        f, p = self.interrupt()
        archive = self.current.with_suffix(".json.settled")
        def retire(*args):
            self.current.rename(archive)
            return p.builder.return_value
        p.builder.side_effect = retire
        self.assertIsNone(self.resume())
        self.assertTrue(archive.is_file())
        self.assertFalse(self.current.exists())
        self.assertEqual(p.client.stage_compact_report.call_count, 2)
        p.client.planned_gold_batch.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_a_report_placed_on_a_disconnected_block_is_not_promoted(self):
        f, p = self.interrupt()
        f.g.tip = self.flow.core.blocks[-1] = "34" * 32
        p.client.gold_followup_head = f.g.tip
        self.assertIsNone(self.resume())
        self.assertEqual(self.journal.read_bytes(), self.original)
        self.assertEqual(p.client.stage_compact_report.call_count, 2)
        p.client.planned_gold_batch.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_new_parent_while_certifying_leaves_all_signatures_alone(self):
        f, p = self.interrupt()
        def reorg(*args):
            f.g.tip = self.flow.core.blocks[-1] = "34" * 32
            return p.builder.return_value
        p.builder.side_effect = reorg
        self.assertIsNone(self.resume())
        self.assertEqual(self.journal.read_bytes(), self.original)
        self.assertEqual(p.client.stage_compact_report.call_count, 2)
        p.client.planned_gold_batch.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_another_ticket_takes_the_publisher_slot_during_certification(self):
        f, p = self.interrupt()
        pending = p.root / "gold-pending-publication.json"
        def replace(*args):
            pending.write_bytes(b"other ticket")
            return p.builder.return_value
        p.builder.side_effect = replace
        self.assertIsNone(self.resume())
        self.assertEqual(pending.read_bytes(), b"other ticket")
        self.assertEqual(p.client.stage_compact_report.call_count, 2)
        p.client.planned_gold_batch.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_batch_prepared_before_e_does_not_authorize_a_new_quote_at_e(self):
        f, p = self.interrupt()
        f.now += m.exp.HOUR - 1
        batch = p.client.planned_gold_batch.side_effect
        def finish_at_e(*args, **kw):
            result = batch(*args, **kw)
            f.now += 1
            return result
        p.client.planned_gold_batch.side_effect = finish_at_e
        self.assertIsNone(self.resume())
        p.client.planned_gold_batch.assert_called_once()
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_pre_e_quote_can_finish_without_starting_another_one(self):
        f, p = self.interrupt()
        f.now += m.exp.HOUR - 1
        def admitted_before_e(*args, **kw):
            admitted = self.flow.quote(*args, **kw)
            f.now += 1
            return admitted
        p.client.planned_gold_work.side_effect = admitted_before_e
        self.assertTrue(self.resume()["accepted"])
        p.client.planned_gold_work.assert_called_once()
        p.client.submit_planned_gold.assert_called_once()

    def test_normal_callback_obeys_the_same_member_retry_deadline(self):
        f, p = self.interrupt()
        f.now += m.exp.HOUR - 1
        batch = p.client.planned_gold_batch.side_effect
        def finish_at_e(*args, **kw):
            result = batch(*args, **kw)
            f.now += 1
            return result
        p.client.planned_gold_batch.side_effect = finish_at_e
        self.assertTrue(self.flow.fixture.publish()["initial_gold_retry"])
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_wall_clock_step_back_cannot_extend_the_last_certificate_budget(self):
        f, p = self.interrupt()
        f.now += m.exp.HOUR - 1
        with patch("light_ticket_cycle.monotonic", return_value=1000) as clock:
            def finish_late(*args):
                clock.return_value += 2
                return p.builder.return_value
            p.builder.side_effect = finish_late
            self.assertIsNone(self.resume())
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_wall_clock_step_back_during_preparation_cannot_delay_e(self):
        f, p = self.interrupt()
        f.now += m.exp.HOUR - 1
        batch = p.client.planned_gold_batch.side_effect
        with patch("light_ticket_cycle.monotonic", return_value=1000) as clock:
            def finish_late(*args, **kw):
                result = batch(*args, **kw)
                clock.return_value += 2
                return result
            p.client.planned_gold_batch.side_effect = finish_late
            self.assertIsNone(self.resume())
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_inclusion_lookup_is_charged_to_the_same_monotonic_hour(self):
        f, p = self.interrupt()
        f.now += m.exp.HOUR - 1
        observe = p.client.observe_compact_report
        with patch("light_ticket_cycle.monotonic", return_value=1000) as clock:
            def slow(*args, **kw):
                result = observe(*args, **kw)
                clock.return_value += 2
                return result
            p.client.observe_compact_report = slow
            self.assertIsNone(self.resume())
        self.assertEqual(p.client.stage_compact_report.call_count, 1)
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_1479_expired_member_keeps_its_inclusion(self):
        f, p = self.interrupt(1479)
        f.now += m.exp.HOUR
        self.assertIsNone(self.resume())
        self.assertTrue(f.settlement.batches.has_canonical(self.request, self.flow.core.head()))
        self.assertEqual(self.journal.read_bytes(), self.original)
        self.assertEqual(p.client.stage_compact_report.call_count, 1)
        p.client.submit_planned_gold.assert_not_called()

    def test_a_later_generation_on_the_same_lane_is_never_replaced(self):
        f, p = self.interrupt()
        state = json.loads(self.current.read_bytes())
        state["report_root"] = "ee" * 32
        self.current.write_text(json.dumps(state), encoding="utf-8")
        self.assertIsNone(self.resume())
        self.assertEqual(json.loads(self.current.read_bytes()), state)
        self.assertEqual(p.client.stage_compact_report.call_count, 1)
        p.client.submit_planned_gold.assert_not_called()
