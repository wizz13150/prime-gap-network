"""H8, H9, H14, H18. A miner leaving before its beacon delays every opening."""
import unittest
from incident_audits_dialogue import Dialogue, f, report, OpeningKind


class MissedBeacons(Dialogue):
    def setUp(self):
        super().setUp()
        rows = [report(h) for h in (8, 9, 14, 18)]
        for r in rows:
            self.core.include(r, r.range_number+1)
            self.retain(r)
        self.expected = {r.request for r in rows}
        self.core.move(19)
        self.b.open_audits.step()
        self.offline = {j.opening.subject for j in self.miner(self.b, f.AUDITOR).open_audit_round(self.core.head)}

    @unittest.expectedFailure
    def test_defaut_ouvert_offline_before_four_beacons(self):
        """The peer still needs the owner's opening on the current chain."""
        self.assertEqual(self.offline, self.expected)

    def test_return_recovers_four_openings_and_eight_slots(self):
        self.miner(self.a, f.OWNER).open_audit_round(self.core.head)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 4, self.notes)
        self.finish(self.expected)
