# Alex, 14 Dec 2026: Expires was empty on 3 unsettled rows of WIZZ. Every unsettled row takes E signed in its claim.
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/engine/gold"), str(ROOT / "src/engine/runtime_host"), str(ROOT / "src/protocol")]

from planned_work_gateway import PlannedWorkGateway  # noqa: E402


class Claims:
    def signed_hours(self):
        return {("a" * 64, "0014" + "11" * 20): 1797275994, ("c" * 64, "0014" + "33" * 20): 1797270000}


class ClaimSignedHours(unittest.TestCase):
    def test_unsettled_rows_take_the_claim_hour(self):
        gateway = PlannedWorkGateway.__new__(PlannedWorkGateway)
        gateway._chain_claims, gateway.genesis = Claims(), "00" * 32
        leases = [dict(request="a" * 64, miner_script="0014" + "11" * 20, state="audits_assigned"),
                  dict(request="b" * 64, ticket_request="c" * 64, miner_script="0014" + "33" * 20),
                  dict(request="a" * 64, miner_script="0014" + "11" * 20, settlement_height=318),
                  dict(request="a" * 64, miner_script="0014" + "11" * 20, issued_time=5, deadline_time=3605),
                  dict(request="d" * 64, miner_script="0014" + "44" * 20)]
        gateway._add_claim_signed_hours({"state": {"leases": leases}})
        self.assertEqual((leases[0]["deadline_time"], leases[0]["issued_time"]), (1797275994, 1797275994 - 3600))
        self.assertEqual(leases[0]["compute_deadline_source"], "issuer_hour")
        self.assertEqual(leases[1]["deadline_time"], 1797270000)
        self.assertNotIn("deadline_time", leases[2])  # settled keeps "Settled"
        self.assertEqual(leases[3]["deadline_time"], 3605)  # an hour already known is never replaced
        self.assertNotIn("deadline_time", leases[4])  # unknown claim: no invented hour


if __name__ == "__main__":
    unittest.main()
