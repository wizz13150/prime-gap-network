"""An expired neighbour neither revokes the winner nor authorizes a different claim."""
import unittest

import test_production_reservation_history as hist


class QuotedBatch(unittest.TestCase):
    def prepare(self, relayed=False):
        f = hist.ProductionHistory()
        f.setUp()
        self.addCleanup(f.doCleanups)
        f.mixed_batch(relayed=relayed)
        f.settlement.prepare(f.job)
        f.expire_member()
        return f

    def test_only_exact_claim_and_root_survive(self):
        f = self.prepare()
        batch = f.settlement.batches
        claim, root = f.job["claim"], f.job["commitment"]
        for different, other in [(None, root), (claim + "00", root), (claim, "00"*32)]:
            with self.assertRaises(hist.exp.InvalidScope):
                batch.require(f.key, other, claim=different)
        f.submit_prepared()
        self.assertEqual(batch.report_place(f.winner.request, f.winner.owner, 22)["block"], hist.exp.BLOCK)

    def test_relay_cannot_submit_locally(self):
        f = self.prepare(relayed=True)
        with self.assertRaises(hist.exp.InvalidScope):
            f.settlement.submit(f.intent)
        f.settlement.batches.require(f.key, f.job["commitment"], claim=f.job["claim"], relayed=True)

    def test_winner_expiry_revokes_unsubmitted_quote(self):
        f = self.prepare()
        f.now = f.winner.deadline
        f.service.window()
        with self.assertRaises(hist.exp.InvalidScope):
            f.settlement.submit(f.intent)

    def check_requote(self, retire):
        import test_m20_deposit as m20
        import test_gold_production_cycle as cycle
        from light_work_client import WorkHeadChanged
        f = m20.ProductionDeposits()
        f.setUp()
        self.addCleanup(f.doCleanups)
        old = f.ordinary(1466)
        f.f.settlement.stage_report(old)
        deadline = hist.exp.reservation(1466).deadline
        f.f.now = deadline - 1
        send = f.p.client.submit_planned_gold.side_effect

        def submit(*args, **kwargs):
            f.f.now = deadline
            if retire:
                f.f.service.admission_ranges(f.f.service.window(), 1466)
            f.restart()
            try:
                return send(*args, **kwargs)
            except hist.exp.InvalidScope as error:
                raise cycle.h440.WorkConnectionError(str(error)).at(
                    ("offline", 0, None), "/v1/planned-gold-submit", 400) from error

        f.p.client.submit_planned_gold.side_effect = submit
        with self.assertRaises(WorkHeadChanged):
            f.fx.produce(1478)
        original = dict(f.p.work)
        self.assertNotIn(1478, f.fx.core.claims)
        receipt = f.fx.fixture.publish()
        self.assertTrue(receipt["accepted"])
        self.assertIn(1478, f.fx.core.claims)
        self.assertEqual(f.p.work["assigned_ticket"], original["assigned_ticket"])
        self.assertEqual(len(f.templates[-1][14]), 1)
        self.assertNotIn(old["deposit"], f.templates[-1][14])
        self.assertEqual(f.p.client.submit_planned_gold.call_count, 2)

    def test_autonomous_requote_after_reaper_and_restart(self):
        self.check_requote(True)

    def test_autonomous_requote_before_reaper_and_restart(self):
        self.check_requote(False)
