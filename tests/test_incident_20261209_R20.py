"""R20. Missing address guidance and network observations with an idle miner."""
import unittest
from incident_mining_screen import readings


class NetworkWhileIdle(unittest.TestCase):
    def test_missing_address_explained_on_rail_only_when_needed(self):
        views = readings('network')['network']
        absent, idle = views['noAddress'], views['idle']
        self.assertEqual(absent['stage'], 'needs_address')
        self.assertIn('receiving address', absent['detail'])
        self.assertIn('Wallet', absent['status'])
        self.assertEqual(idle['stage'], 'ready')
        self.assertNotIn('Wallet', idle['status'])

    def test_network_reads_without_local_computation_or_an_address(self):
        views = readings('network')['network']
        for mode in ('noAddress', 'idle'):
            with self.subTest(mode=mode):
                rows = views[mode]['panel']
                self.assertTrue(rows['available'])
                self.assertFalse(rows['delayed'])
                self.assertNotIn('Registered operators', rows)  # nobody registers on this chain: always 0
                self.assertNotIn('All-time miners', rows)  # Alex, 25 Dec 2026: the cards at work and their miners, now
                self.assertEqual(rows['Active miners'], '2')
                self.assertEqual(rows['Network power'], '2 Tpos/s')
                self.assertEqual(rows['Reports pending'], '4')
                self.assertEqual(rows['Audits available'], '2')
                self.assertEqual(rows['Gold'], '—')
