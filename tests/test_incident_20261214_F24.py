"""F24 — the local protected identity becomes available without restarting Horizon."""
import unittest
from incident_gold_social import readings


class F24(unittest.TestCase):
    def setUp(self):
        data = readings()
        self.assertEqual(data["binding_before"], (1, 1, 1, 0, 1))
        self.observed = data["binding_after"]
        self.assertEqual(self.observed[:2], (0, 1))

    def test_lier_profil_apres_creation_dans_la_session(self):
        self.assertEqual(self.observed[2:], (1, 0, 1),
                         "F24 · l’identité apparaît mais le signataire reste absent")

    def test_no_binding_without_consent(self):
        data = readings()
        self.assertEqual(data["binding_missing"], (0, 0, 0, 0, 0))
        self.assertEqual(data["binding_refused"], (0, 1, 1, 0, 0))
