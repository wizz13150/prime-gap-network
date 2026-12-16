"""R29. Classification of pinned local node certificates without a socket."""
import unittest
from incident_diagnostic_views import readings


class LocalCertificate(unittest.TestCase):
    def test_self_signed_expected_and_other_certificates(self):
        data = readings()['certificates']
        own = data['own']
        self.assertTrue(own['accepted'] and own['matched'])
        self.assertEqual((own['pinned'], own['refused']), (1, 0))
        self.assertEqual(own['line']['state'], 'OK')
        for key in ['unknown', 'wrongName']:
            with self.subTest(key=key):
                refused = data[key]
                self.assertFalse(refused['accepted'])
                self.assertEqual((refused['pinned'], refused['refused']), (0, 1))
                self.assertEqual(refused['line']['state'], 'Problem')
                self.assertIn('security certificate', refused['line']['evidence'])

    def test_other_key_keeps_its_own_diagnosis(self):
        other = readings()['certificates']['different']
        self.assertFalse(other['accepted'] or other['matched'])
        self.assertEqual(other['line']['state'], 'Problem')
        self.assertIn('different key', other['line']['evidence'])
        self.assertEqual((other['pinned'], other['refused']), (0, 0))
