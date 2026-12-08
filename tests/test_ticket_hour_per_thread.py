"""Two planned tickets computed at once each keep their own hour end (audit M11)."""
import json
import sys
import tempfile
import unittest
from pathlib import Path
from threading import Barrier, Thread
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
for path in ("src/engine/gold", "src/engine/runtime_host",
             "src/engine/cpu_auditor/shared_service", "src/protocol"):
    sys.path.insert(0, str(ROOT / path))

from light_ticket_cycle import TICKET_HOUR_ENDS, LightTicketCycle


class Stop(Exception):
    """Ends the computation once the deadline it saw is recorded."""


class TicketHourPerThread(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        work = json.loads((ROOT / "tests/fixtures/network/issued-work.json").read_bytes())
        self.work = work
        self.cycle = LightTicketCycle(SimpleNamespace(genesis=work["genesis"]), actor="owner",
                                      actor_script="owner", sign=None, state=Path(temporary.name))
        self.job = dict(start="1000", end="2000", threshold_policy={"sha256": "ab" * 32})

    def run_two(self, hours):
        barrier, seen = Barrier(len(hours)), {}

        def compute(name):
            def run_job(_job):
                barrier.wait(timeout=10)  # every computation has set its deadline before any reads
                barrier.wait(timeout=10)
                seen[name] = self.cycle.ticket_hour_ends
                raise Stop
            return run_job

        def one(name, hour):
            ticket = f"{name}{self.work['ticket'][len(name):]}"
            assignment = dict(self.work, ticket=ticket, request_id=ticket, **{TICKET_HOUR_ENDS: hour})
            with self.assertRaises(Stop):
                self.cycle.compute_planned(assignment, compute(name))

        with patch("light_ticket_cycle.prepare_native_ticket", return_value=self.job):
            threads = [Thread(target=one, args=item) for item in hours.items()]
            for thread in threads:
                thread.start()
            for thread in threads:
                thread.join(timeout=20)
        return seen

    def test_concurrent_computations_keep_their_own_hour(self):
        hours = {"aa": 1_700_000_100, "bb": 1_700_000_200, "cc": None}
        self.assertEqual(self.run_two(hours), hours)

    def test_deadline_is_cleared_after_computation(self):
        self.run_two({"dd": 1_700_000_300})
        self.assertIsNone(self.cycle.ticket_hour_ends)

    def test_other_threads_see_no_deadline(self):
        self.assertIsNone(self.cycle.ticket_hour_ends)
        with self.assertRaises(AttributeError):
            self.cycle.ticket_hour_ends = 5  # read-only: only compute_planned sets it


if __name__ == "__main__":
    unittest.main()
