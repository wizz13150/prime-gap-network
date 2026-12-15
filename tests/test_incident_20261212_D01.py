"""H66–67. Twelve placements recovered late, before the next owner round."""
from incident_audits_dialogue import Dialogue, OpeningKind, f, report, subject


class DelayedPlacements(Dialogue):
    def test_recover_non_winners_across_two_blocks(self):
        # Eight ticket numbers documented, four anonymous members of the same lots.
        rows = [report(n) for n in (103, 195, 211, 225, 246, 262, 275, 251, 801, 802, 803, 804)]
        self.core.move(68)
        first = self.batch(self.b, rows[:6], 66)
        second = self.batch(self.b, rows[6:], 67)
        self.start(rows, 76)
        self.assertFalse(self.a.open_audits.openings)
        for h, data, members in ((77, first, rows[:6]), (83, second, rows[6:])):
            self.core.move(h)
            self.send_batch(data, self.a)
            for r in members:
                self.assertEqual(self.b.batches.report_place(r.request, f.OWNER, h),
                                 self.a.batches.report_place(r.request, f.OWNER, h))
            self.owner.open_audit_round(self.core.head)
        self.core.move(84)
        self.owner.open_audit_round(self.core.head)
        expected = {subject(r, False) for r in rows}
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 12, self.notes)
        self.finish(expected)
