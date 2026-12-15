"""D04. Branch moves after verification and before a placement can be persisted."""
from unittest.mock import patch
from incident_audits_dialogue import Dialogue, PlacedBatchKind, block, f, report, subject
from light_gateway import CoreObservationError


class OrphanPlace(Dialogue):
    def test_retry_uses_the_canonical_block_only(self):
        r = report(251)
        self.core.move(77)
        data = self.batch(self.b, [r], 67)
        kind = PlacedBatchKind(self.a)
        self.assertIs(kind.verify(data), True)
        with patch.object(kind.batches, 'keep_placed', side_effect=CoreObservationError("busy")):
            with self.assertRaises(CoreObservationError):
                kind.deliver(data)
        self.core.orphans[block(67)] = 67
        self.core.chain[67] = block(67, "fork")
        self.assertEqual(kind.pieces(), [])
        self.assertIsNone(self.a.batches.report_place(r.request, f.OWNER, 77))
        self.start([r], 77)
        self.assertFalse(self.a.open_audits.openings)
        del self.core.chain[67], self.core.orphans[block(67)]
        self.assertEqual(kind.pieces(), [data])
        self.owner.open_audit_round(self.core.head)
        self.finish({subject(r, False)}, peer=self.a)
