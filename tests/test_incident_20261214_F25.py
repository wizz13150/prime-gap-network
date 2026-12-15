"""F25 — the same miner with no chain timestamp seen by two different clients."""
import unittest
from incident_gold_social import readings


class F25(unittest.TestCase):
    def setUp(self):
        data = readings()
        self.assertEqual(data["dated"][0], 1000)
        self.observed = [data[k] for k in ("observed2030", "observed2100")]

    @unittest.expectedFailure
    def test_defaut_ouvert_heure_locale_sans_indication_de_provenance(self):
        for timestamp, local_label in self.observed:
            self.assertTrue(timestamp == -1 or local_label,
                            f"F25 · heure locale présentée comme celle du premier travail {self.observed}")
