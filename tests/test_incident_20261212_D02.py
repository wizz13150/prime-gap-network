"""D02. Transport acceptance precedes a recoverable SQLite write failure."""
from unittest.mock import patch
from incident_audits_dialogue import Dialogue, PlacedBatchKind, f, report, subject
from light_gateway import CoreObservationError


class BusyDatabase(Dialogue):
    def test_no_second_announcement_required(self):
        r = report(275)
        self.core.move(77)
        data = self.batch(self.b, [r], 67)
        kind = PlacedBatchKind(self.a)
        self.assertIs(kind.verify(data), True)
        with patch.object(kind.batches, 'keep_placed', side_effect=CoreObservationError("busy")):
            with self.assertRaises(CoreObservationError):
                kind.deliver(data)
        self.assertIsNone(self.a.batches.report_place(r.request, f.OWNER, 77))
        self.assertEqual(kind.pieces(), [data])
        self.assertEqual(kind.pieces(), [data])
        self.assertEqual(len(self.a.batches.placement_page(0, 0, 10, False)), 1)
        self.start([r], 78)
        self.finish({subject(r, False)}, peer=self.a)
