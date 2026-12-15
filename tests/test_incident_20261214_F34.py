"""F34 — a local name must not fall through to a remote connection."""
import unittest
from incident_gold_social import readings


class F34(unittest.TestCase):
    def setUp(self):
        data = readings()
        self.assertEqual(data["name_before"], (1, 1, 1, 0, 1))
        self.observed = data["name_after"]
        self.assertEqual(self.observed[:2], (0, 1))

    def test_nom_local_apres_attente_sans_demande_distante(self):
        self.assertEqual(self.observed[2:], (1, 0, 1),
                         "F34 · la demande de nom local est envoyée au raccord distant")

    def test_local_refusal_or_temporary_absence_never_switches_wallets(self):
        data = readings()
        self.assertEqual(data["name_unavailable"], (0, 1, 0, 0, 0))
        self.assertEqual(data["name_refused"], (0, 1, 1, 0, 0))

    def test_key_appears_between_retry_and_consent(self):
        self.assertEqual(readings()["name_after_retry"], (0, 0, 1, 0, 1))

    def test_existing_remote_and_paired_routes(self):
        data = readings()
        self.assertEqual(data["name_missing"], (0, 0, 0, 1, 0))
        self.assertEqual(data["name_paired"], (1, 1, 1, 0, 1))
