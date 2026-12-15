"""Before a beacon no suitable challenge exists. Distinguish idle from dropped work."""
import unittest
from incident_audits_dialogue import Dialogue, f, report, OpeningKind


class Availability(Dialogue):
    def setUp(self):
        super().setUp()
        r=report(735)
        self.core.include(r,318)
        self.start([r],318)
        auditor=self.miner(self.b,f.AUDITOR)
        self.early=auditor.open_audit_round(self.core.head)
        self.assertFalse(self.a.open_audits.openings)
        self.assertEqual(auditor.cycle.computations,0)
        self.core.move(319)
        self.owner.open_audit_round(self.core.head)
        self.assertEqual(self.transfer(OpeningKind,self.a,self.b),1)
        self.assertEqual(len(self.b.open_audits.openings[r.request][0].partitions),2)
        self.finish({r.request})

    @unittest.expectedFailure
    def test_defaut_ouvert_no_guaranteed_audits_at_start_without_a_beacon(self):
        """Availability request, not a consensus violation. No artificial third slot."""
        self.assertTrue(self.early)
