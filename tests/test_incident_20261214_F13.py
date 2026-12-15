"""The peer recovers a place after a delivery failure and a cold restart."""
from unittest.mock import patch
from incident_audits_dialogue import Dialogue, f, report, OpeningKind, subject
from light_gateway import CoreObservationError


class ColdPlace(Dialogue):
    def test_storage_unavailable_then_verified_proof_survives_restart(self):
        r = report(1209)
        self.core.move(361)
        self.batch(self.a, [r], 361)
        self.start([r], 362)
        with patch.object(self.b.batches, "opening_place", side_effect=CoreObservationError("busy")):
            self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 1)
        self.assertIsNone(self.b.batches.report_place(r.request, r.owner, 362, r))
        self.b.open_audits.step()
        self.b.open_audits.stop()
        peer = self.peer(f.AUDITOR)
        self.assertFalse(peer.open_audits.openings)
        place = peer.batches.report_place(r.request, r.owner, 362, r)
        self.assertEqual(place['block'], self.core.at(361))
        self.assertEqual(self.transfer(OpeningKind, self.a, peer), 1)
        self.finish({subject(r, False)}, peer=peer)
