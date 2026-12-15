"""Three reports pending since H316. Separate submission, inclusion and draw."""
import unittest
from incident_audits_dialogue import Dialogue, f, report, OpeningKind, subject


class BeforeInclusion(Dialogue):
    def setUp(self):
        super().setUp()
        self.rows = [report(1000+i, request=p.ljust(64,'0')) for i,p in
                     enumerate(('115c985a','6354c555','11d8aae0'))]
        self.start(self.rows, 316)
        self.first = set(self.a.open_audits.openings)
        for _ in range(3):
            self.owner.open_audit_round(self.core.head)
        self.assertEqual(len(self.a.pages), 4)
        self.assertTrue(all(set(page) == {r.request for r in self.rows} for page in self.a.pages))

    @unittest.expectedFailure
    def test_defaut_ouvert_submission_alone_is_insufficient_for_an_audit(self):
        """Current draw requires a block and its beacon even for a delivered report."""
        self.assertEqual(self.first, {subject(r, False) for r in self.rows})

    def test_current_chain_waits_until_beacon_and_both_slots_settle(self):
        self.assertFalse(self.a.open_audits.openings)
        self.core.move(317)
        self.batch(self.a, self.rows, 317)
        self.owner.open_audit_round(self.core.head)
        self.assertFalse(self.a.open_audits.openings)
        self.assertEqual(self.a.open_audits.own_openings_pending(), 3)
        self.owner.open_audit_round(self.core.move(318))
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 3, self.notes)
        self.finish({subject(r, False) for r in self.rows})
