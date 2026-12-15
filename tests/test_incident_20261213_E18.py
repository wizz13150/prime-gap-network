"""A full page of paid files must not defer an unrelated newly eligible audit."""
from incident_audits_dialogue import Dialogue, OpeningKind, f, report


class PaidFirstPage(Dialogue):
    def test_answer_before_next_mining_ticket(self):
        rows = [report(i) for i in range(414, 423)]
        for r in rows:
            self.core.include(r, 99)
        self.core.settled.update(r.request for r in rows[:-1])
        self.start(rows, 100)
        self.assertEqual(self.a.pages, [[r.request for r in rows[:8]], [rows[-1].request]])
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 1)
        miner = self.miner(self.b, f.AUDITOR)
        job, = miner.prepare_audits(lambda: bool(self.b.pages), limit=1)
        self.assertEqual(job.opening.subject, rows[-1].request)
        self.assertTrue(miner.compute(job))
        self.respond(self.b, f.OTHER, {rows[-1].request})
        self.assertIsNotNone(self.qualify(self.b, {rows[-1].request}))
