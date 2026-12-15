"""H362/H375/H377. Thirty-two active files, four pages and one source of jobs."""
from incident_audits_dialogue import Dialogue, OpeningKind, report, subject


class BusyOwner(Dialogue):
    def test_seventeen_members_and_late_winners_at_first_beacon(self):
        late = [report(4000+i, request=prefix+"00"*28)
                for i, prefix in enumerate(("ab9886b1", "7b47e826"))]
        rows = [report(i) for i in range(1, 31)] + late
        self.core.move(362)
        self.batch(self.a, rows[1:17], 362, winner=rows[0])
        self.start(rows, 363)
        self.assertEqual(list(map(len, self.a.pages)), [8]*4)
        expected = {subject(r, i == 0) for i, r in enumerate(rows[:17])}
        self.assertEqual(set(self.a.open_audits.openings), expected)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 17)
        self.finish(expected)
        for h, r in zip((375, 377), late):
            self.a.open_audits.step()
            self.b.open_audits.step()
            self.core.include(r, h)
            self.core.move(h+1)
            self.a.pages.clear()
            self.owner.open_audit_round(self.core.head)
            self.assertTrue(all(0 < len(page) <= 8 for page in self.a.pages))
            self.assertGreaterEqual(self.transfer(OpeningKind, self.a, self.b), 1)
            self.finish({r.request})
