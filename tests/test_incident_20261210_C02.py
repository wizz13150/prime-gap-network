"""Fresh owner offline at admission on 093328ec. H2 and H3."""
import unittest
from incident_audits_dialogue import Dialogue, f, report, OpeningKind


class InstallerExit(Dialogue):
    genesis = "093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5"

    def setUp(self):
        super().setUp()
        self.rows = [report(h, chain=self.genesis) for h in (2, 3)]
        for h, row in enumerate(self.rows, 2):
            self.core.include(row, h)
            self.retain(row)
            self.core.move(h)
            before = self.b.open_audits.draw(row.range_number)
            self.assertNotIn("beacon", before)
        self.core.move(4)
        self.b.open_audits.step()
        for r in self.rows:
            self.assertIn("beacon", self.b.open_audits.draw(r.range_number))
        self.expected = {r.request for r in self.rows}
        self.offline = {j.opening.subject for j in self.miner(self.b, f.AUDITOR).open_audit_round(self.core.head)}

    @unittest.expectedFailure
    def test_defaut_ouvert_offline_installers_never_open(self):
        """Neither installer remained available to sign after its beacon."""
        self.assertEqual(self.offline, self.expected)

    def test_if_both_open_before_leaving_the_auditors_finish(self):
        self.miner(self.a, f.OWNER).open_audit_round(self.core.head)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 2)
        self.finish(self.expected)
