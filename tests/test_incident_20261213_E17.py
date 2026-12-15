"""D11. Six public report IDs, anchors, samples and ranks. Other queue IDs model
the 194 settled files plus one unlinked file, not a byte copy of the owner's disk.
"""
from dataclasses import replace
from incident_audits_dialogue import Dialogue, OpeningKind, f, report, subject
from incident_audits_d11 import LEAVES, ANCHORED, SAMPLES


class SixReceipts(Dialogue):
    def test_201_at_h112_late_delivery_on_second_peer(self):
        ranks = {90: 407, 106: 418, 134: 384, 145: 324, 163: 386, 182: 422}
        self.core.chain.update(ANCHORED)
        self.core.move(112)
        reports = {n: replace(report(n, request=rid), count_root=c, scientific_root=s)
                   for n, (rid, c, s) in LEAVES.items()}
        retained = []
        previous = 0
        for rank, n in ranks.items():
            first = previous + 1
            previous = int(reports[n].request, 16)
            for i in range(len(retained)+1, rank):
                retained.append(report(5000+i, request=f"{first+i:064x}"))
            retained.append(reports[n])
        for i in range(len(retained)+1, 202):
            retained.append(report(5000+i, request=f"{previous+i:064x}"))
        for r in retained[:-1]:
            if r.range_number >= 5000:
                self.core.include(r, 80)
                self.core.settled.add(r.request)
        self.assertEqual(len(self.core.settled), 194)
        for h, n in ((96, 384), (99, 422), (101, 324), (102, 386)):
            piece = self.batch(self.b, [reports[n]], h, winner=reports[407] if h == 96 else None)
            self.send_batch(piece, self.a)
        self.core.include(reports[418], 97)
        self.start(retained, 112)
        pages = self.a.pages
        self.assertEqual(list(map(len, pages)), [8]*25 + [1])
        offered = sum(pages, [])
        self.assertEqual(len(set(offered)), 201)
        for rank, n in ranks.items():
            self.assertEqual(offered[rank-1], reports[n].request)
        expected = {subject(r, n in (407, 418)) for n, r in reports.items()}
        self.assertEqual(set(self.a.open_audits.openings), expected, self.notes[:3])
        for op, *_ in self.a.open_audits.openings.values():
            self.assertEqual([list(group) for group in op.partitions], SAMPLES[op.report.range_number+1])
        self.assertFalse(self.b.open_audits.openings)
        self.core.move(113)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 6)
        self.assertTrue(self.core.settled.isdisjoint(expected))
        self.finish(expected)
        self.assertEqual(len(self.core.settled), 200)
        for r in retained:
            path = self.folder / f.OWNER / 'compact-audits' / (r.request + '.json')
            self.assertTrue(path.exists() or path.with_suffix('.settled').exists(), path)
