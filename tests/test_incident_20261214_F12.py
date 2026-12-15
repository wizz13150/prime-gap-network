"""Close signal exposed to Horizon. The Qt window itself is outside Python."""
from unittest.mock import patch
from incident_audits_dialogue import Dialogue, f, report, OpeningKind
from relay_open_audits import report_wire


class CloseGuard(Dialogue):
    def test_unknown_stale_busy_opened_and_second_identity(self):
        r = report(1209)
        self.core.include(r, 361)
        self.core.move(361)
        service = self.a.open_audits
        self.assertIsNone(service.own_openings_pending())
        self.assertEqual(service.miner_work(f.OWNER, [report_wire(r)])['open'], [])
        self.assertEqual(service.own_openings_pending(), 1)
        with patch("relay_open_audits.time.monotonic", return_value=service._own_seen + 10_000):
            self.assertIsNone(service.own_openings_pending())
        self.assertIsNone(self.b.open_audits.own_openings_pending())
        self.start([r], 362)
        self.assertEqual(service.own_openings_pending(), 0)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 1)
        self.a.open_audits.stop()
        self.finish({r.request})
