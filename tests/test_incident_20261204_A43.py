"""A43. The paired batch takes a whole report, then one missing slot on another report."""
from incident_audits_anciens import LegacyRelay, fx


class PairAndCatchUp(LegacyRelay):
    def test_pair_and_partial_report_after_restart(self):
        a, b = self.issue(43), self.issue(44)
        self.offer_slot(b, 0)
        first = self.miner(fx.OTHER)
        [past] = self.batch(first)
        self.assertEqual(self.key(past), (b.request, 0))
        self.assertTrue(first.compute(past))
        accepted = self.offer_slot(b, 0)
        for report, slot in ((b, 1), (a, 1), (a, 0)):
            self.offer_slot(report, slot)
        ordered = [(a.request, 0), (a.request, 1), (b.request, 1)]
        audit = self.miner()
        batch = self.batch(audit)
        self.assertEqual([self.key(g) for g in batch], ordered)
        self.assertEqual(len({g.lease for g in batch}), 3)
        self.now += 1
        self.restart()
        resumed = self.miner()
        fresh = self.batch(resumed)
        self.assertEqual([self.lease(g) for g in fresh], [self.lease(g) for g in batch])
        for grant in fresh:
            self.assertTrue(resumed.compute(grant))
        self.restart()
        self.assertEqual(self.batch(self.miner()), ())
        self.assertEqual(self.batch(self.miner(fx.OTHER)), ())
        self.assertEqual(self.offer_slot(b, 0), accepted)
        self.assertEqual(self.calculated, [(b.request, 0), *ordered])
        self.assertEqual(len({reply["id"] for reply in self.replies}), 4)
