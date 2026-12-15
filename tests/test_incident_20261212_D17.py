"""D17 — weekly consensus cutoff vs native RPC projection on the same simulated branch."""
import unittest
from incident_gold_native import observations
from incident_gold_publications import COIN


class D17(unittest.TestCase):
    def setUp(self):
        self.results = observations()
        self.assertEqual([self.results[k][1] for k in ("close13", "close14")], [0, 13])

    def test_weekly_accrual_split_rounding_and_replay(self):
        pot, *paid = self.results["pot"]
        self.assertEqual(pot, 13 * 125 * COIN // 10)
        unit, remainder = divmod(pot, 7)
        self.assertEqual(paid, [unit + 1] * remainder + [unit] * (7 - remainder))
        self.assertEqual(sum(paid), pot)
        self.assertEqual(self.results["replay"], (0, 0, 13))
        self.assertEqual(self.results["rpc_replay"], self.results["replay"])
        self.assertEqual(self.results["next"], (13, 13, 8 * 125 * COIN // 10))

    def test_projection_hebdomadaire_dimanche_et_lundi(self):
        self.assertEqual([self.results[k][0] for k in ("close13", "close14")],
                         [self.results[k][1] for k in ("close13", "close14")],
                         "D17 · le RPC annonce encore le multiple de dix Gold")
        # RPC and settlement heights, followed by the projected pot.
        self.assertEqual(self.results["close13"][2:], (0, 0, 0))
        self.assertEqual(self.results["close14"][2:], (13, 13, self.results["pot"][0]))

    def test_last_gold_sets_credit_height_and_damaged_history_fails_closed(self):
        self.assertEqual(self.results["gap"], (11, 11, 12, 12, 11 * 125 * COIN // 10))
        self.assertEqual(self.results["bad_history"], (1, 1))

    def test_no_new_payment_for_a_week_closed_without_recipients(self):
        self.assertEqual(self.results["waiting"], (13, 13, 0))

    def test_active_cursor_retains_its_pot_and_rejects_a_different_branch(self):
        self.assertEqual(self.results["active"], (5, 5, 5 * 125 * COIN // 10, 1))

    def test_historical_chain_keeps_ten_gold_projection_and_parent_height(self):
        self.assertEqual(self.results["historic"], (10, 10, 14, 125 * COIN))
