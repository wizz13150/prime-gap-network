"""F34 — a local name must not fall through to a remote connection."""
import unittest
from incident_gold_social import readings


class F34(unittest.TestCase):
    def setUp(self):
        data = readings()
        self.assertEqual(data["name_before"], (1, 1, 1, 0, 1))
        self.observed = data["name_after"]
        self.assertEqual(self.observed[:2], (0, 1))

    @unittest.expectedFailure
    def test_defaut_ouvert_demande_distante_pour_nom_local_apres_attente(self):
        self.assertEqual(self.observed[2:], (1, 0, 1),
                         "F34 · la demande de nom local est envoyée au raccord distant")
