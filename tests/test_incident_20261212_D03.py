"""Production chunk limit, overlapping delivery order, exact inclusion paths."""
from incident_audits_dialogue import Dialogue, ReportBatch, f, report, subject
from relay_gold import PlacedChunkKind


class LargeBatch(Dialogue):
    def test_slices_pass_between_nodes_before_last_owner_opens(self):
        self.core.move(85)
        rows = [report(n) for n in range(1, 202)]
        batch = ReportBatch(rows, True)
        h = self.core.at(84)
        self.core.roots[h] = batch.root
        members = [[r.request, r.owner, r.count_root, r.scientific_root] for r in rows]
        pieces = PlacedChunkKind(self.b).encode_chunks(h, self.core.at(83), batch.root, members)
        self.assertGreater(len(pieces), 1)
        receiver = PlacedChunkKind(self.a)
        for data in reversed(pieces):
            self.assertIs(receiver.verify(data), True)
            receiver.deliver(data)
        for r in rows:
            place = self.a.batches.report_place(r.request, f.OWNER, 85)
            self.assertIsNotNone(place)
            self.assertEqual(place['position'], batch.positions[r.request])
            self.assertEqual(list(place['path']), list(batch.path_for(r.request)[1]))
        last = rows[-1]
        self.core.include(last, 84, gold=False)
        self.start([last], 85)
        self.finish({subject(last, False)}, peer=self.a)
