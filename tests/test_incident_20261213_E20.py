"""E20 — 42 tickets, same work, distinct receipt times over six ten-minute slots."""
import unittest
from incident_gold_native import observations


class E20(unittest.TestCase):
    def test_grouped_settlements_change_the_hourly_target(self):
        data = observations()
        for timing, half_steps in [("early", 55), ("spread", 56), ("late", 57)]:
            with self.subTest(timing=timing):
                self.assertEqual(data[timing], (6, 42, half_steps * 5, half_steps * 32768))
