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

    @unittest.expectedFailure
    def test_defaut_ouvert_projection_hebdomadaire_dimanche_et_lundi(self):
        self.assertEqual([self.results[k][0] for k in ("close13", "close14")],
                         [self.results[k][1] for k in ("close13", "close14")],
                         "D17 · le RPC annonce encore le multiple de dix Gold")
