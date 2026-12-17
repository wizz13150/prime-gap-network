"""A report whose range is settled or closed in a block is answered as audited, not refused (WIZZ, 17 Dec 2026)."""
from types import SimpleNamespace
import unittest

import test_expired_self_reports  # noqa: F401  (puts the engine on the path)
from light_gateway import CoreObservationError, RoundAlreadyAudited
from planned_work_gateway import PlannedWorkGateway

LIVE = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"


class SettledReport(unittest.TestCase):
    def gateway(self, settled):
        def replay_settled(head, number):
            if settled is None:
                raise CoreObservationError("The local head is not ready")
            self.asked = number
            return settled
        return SimpleNamespace(self_reservations=SimpleNamespace(replay_settled=replay_settled), genesis=LIVE)

    def payload(self, number):
        return {"head_hash": "ab" * 32, "assigned_ticket": "00" * 40 + number.to_bytes(8, "little").hex()}

    def test_a_closed_range_is_answered_as_audited(self):
        with self.assertRaises(RoundAlreadyAudited):
            PlannedWorkGateway._refuse_settled_report(self.gateway(True), self.payload(78))
        self.assertEqual(self.asked, 78)

    def test_an_open_range_goes_on_to_staging(self):
        self.assertIsNone(PlannedWorkGateway._refuse_settled_report(self.gateway(False), self.payload(5)))

    def test_an_unreadable_head_leaves_the_refusal_to_staging(self):
        self.assertIsNone(PlannedWorkGateway._refuse_settled_report(self.gateway(None), self.payload(5)))


if __name__ == "__main__":
    unittest.main()
