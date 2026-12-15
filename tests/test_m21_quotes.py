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
