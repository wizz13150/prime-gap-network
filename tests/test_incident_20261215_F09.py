"""F09. The 16 quiet WIZZ maxima were not archived here. Replay the threshold with
synthetic retained gaps, progress and an actual complete local archive per ticket.
No inference on the original engine, proof of primality, signing or propagation.
"""
from pathlib import Path
import tempfile
import unittest

import test_incident_20261212_E02 as history


class HigherTarget(unittest.TestCase):
    def test_sixteen_active_tickets_without_a_gold_then_first_gap_at_target(self):
        size = history.RANGE_SIZE
        start = 150_000_000_000_000_000_000
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            for i in range(17):
                n = 7001 + i
                lower = start + (n-1)*size + 1
                required = history.tree.minimum_gap_ratio(lower, 57, 2)
                gap = required-2*(1+i%16) if i < 16 else required
                self.assertGreaterEqual(gap, history.tree.minimum_gap_ratio(lower, 55, 2))
                # Check that a stopped reporting stream is distinguished from active misses.
                got = history.QuietHead.run_ticket(self, root, n, lower, gap, threshold=(57, 2),
                                                   check_stall=i == 8)
                with self.subTest(n=n):
                    if i < 16:
                        self.assertIsNone(got)
                    else:
                        self.assertEqual(got, {"lower_prime": str(lower), "gap": str(required)})
