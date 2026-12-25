"""R32. A peer total alone does not demonstrate any inbound connectivity."""
import unittest
from incident_diagnostic_views import readings


class PeerDirections(unittest.TestCase):
    def test_outbound_only_inbound_only_and_mixed_peers(self):
        states = readings()['peers']
        for case, count in [('outbound', 0), ('inbound', 3), ('mixed', 1)]:
            with self.subTest(case=case):
                row = states[case]
                self.assertEqual(row['peers']['state'], 'OK')
                self.assertEqual(row['peers']['evidence'], '3 other computers are connected.')
                self.assertEqual(row['incoming']['state'], 'OK' if count else 'To watch')
                expected = f'{count} incoming connection(s)' if count else 'No incoming connection'
                self.assertTrue(row['incoming']['evidence'].startswith(expected))

    def test_no_contacts_and_unknown_direction_are_distinct(self):
        states = readings()['peers']
        self.assertEqual(states['none']['peers']['state'], 'Problem')
        self.assertEqual(states['none']['incoming']['state'], 'To watch')
        self.assertEqual(states['unknown']['peers']['state'], 'OK')
        self.assertEqual(states['unknown']['incoming']['state'], 'Not measured')
