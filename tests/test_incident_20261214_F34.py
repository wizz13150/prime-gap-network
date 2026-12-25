"""F34. The selected local wallet stays responsible for name consent."""
import unittest
from incident_gold_social import readings


class F34(unittest.TestCase):
    def setUp(self):
        data = readings()
        self.assertEqual(data["name_before"], (1, 1, 1, 1))
        self.observed = data["name_after"]
        self.assertEqual(self.observed[:2], (0, 1))

    def test_local_name_succeeds_after_wallet_appears(self):
        self.assertEqual(self.observed[2:], (1, 1))

    def test_local_refusal_or_temporary_absence_never_switches_wallets(self):
        data = readings()
        self.assertEqual(data["name_unavailable"], (0, 1, 0, 0))
        self.assertEqual(data["name_refused"], (0, 1, 1, 0))

    def test_key_appears_between_retry_and_consent(self):
        self.assertEqual(readings()["name_after_retry"], (0, 0, 1, 1))

    def test_missing_local_wallet_cannot_consent(self):
        self.assertEqual(readings()["name_missing"], (0, 0, 0, 0))
