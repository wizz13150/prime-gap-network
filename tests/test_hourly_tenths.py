"""The hourly target by tenths again (Alex, 18 Dec 2026): Core and engine name the same activation time for 551f12d3,
a parent median time past of 18 Dec 2026 20:00 UTC; every other chain keeps 0."""
import re
import sys
import unittest
from dataclasses import replace
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src" / "engine" / "gold"))
import gold_chain_rules as rules  # noqa: E402

CORE = ROOT / "wallet" / "riecoin-core-upstream-v2606" / "src" / "pgn" / "gold_chain_rules.h"


class OneTime(unittest.TestCase):
    def test_core_and_engine_have_the_same_time(self):
        source = CORE.read_text(encoding="utf-8")
        time, = re.findall(r"HourlyTenthsFrom551f12d3\{(\d+)\}", source)
        self.assertEqual(int(time), 1797624000)
        self.assertEqual(int(time), rules.HOURLY_TENTHS_FROM_551F12D3)
        self.assertEqual(source.count("rules.hourly_tenths_from = HourlyTenthsFrom551f12d3"), 1)
        self.assertEqual(rules.COLOUR_RULES.hourly_tenths_from, rules.HOURLY_TENTHS_FROM_551F12D3)
        self.assertEqual(rules.RULE_TABLE[-1][0][:8], "551f12d3")
        for genesis, row in rules.RULE_TABLE[:-1]:
            self.assertEqual(row.hourly_tenths_from, 0, genesis)

    def test_the_steady_target_has_one_time(self):
        source = CORE.read_text(encoding="utf-8")
        time, = re.findall(r"SteadyTargetFrom551f12d3\{(\d+)\}", source)
        self.assertEqual(int(time), rules.STEADY_TARGET_FROM_551F12D3)
        self.assertEqual(source.count("rules.steady_target_from = SteadyTargetFrom551f12d3"), 1)
        self.assertEqual(rules.COLOUR_RULES.steady_target_from, rules.STEADY_TARGET_FROM_551F12D3)
        for genesis, row in rules.RULE_TABLE[:-1]:
            self.assertEqual(row.steady_target_from, 0, genesis)

    def test_a_gap_is_paid_once_from_the_steady_target_on(self):
        on = replace(rules.COLOUR_RULES, steady_target_from=1797624100)
        self.assertGreater(on.hourly_target_from, 0)
        self.assertEqual([on.one_payment_per_gap(at) for at in (1797624099, 1797624100, None)], [False, True, False])
        self.assertFalse(replace(on, steady_target_from=0).one_payment_per_gap(1797624100))


if __name__ == "__main__":
    unittest.main()
