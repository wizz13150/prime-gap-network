"""A24. Last verified Mining figures stay dated until reconnection."""
from datetime import datetime
import unittest
from incident_mining_screen import readings


class Disconnection(unittest.TestCase):
    def test_loss_keeps_dated_readings_without_marking_them_current(self):
        net = readings()['network']
        live = net['idle']['panel']
        lost = net['lost']
        self.assertTrue(lost['delayed'])
        self.assertIn('last verified', lost['Network'])
        self.assertEqual(net['stillLost'], lost)
        for label in ('Registered operators', 'Reporting miners', 'Reported search', 'Gold merit',
                      'Reports pending', 'Audits available'):
            with self.subTest(label=label):
                self.assertNotEqual(live[label], '—')
                self.assertEqual(lost[label], live[label])
        self.assertIn('Verified UTC', lost)
        stamp = datetime.fromisoformat(lost['Verified UTC'] + '+00:00')
        self.assertLessEqual(datetime.fromisoformat(net['startUtc']), stamp)
        self.assertLessEqual(stamp, datetime.fromisoformat(net['beforeLossUtc']))

    def test_only_the_new_observation_clears_the_warning_and_a_fork_evicts_it(self):
        net = readings()['network']
        returned, replaced = net['returned'], net['replaced']
        self.assertTrue(returned['available'])
        self.assertFalse(returned['delayed'])
        self.assertEqual(returned['Reporting miners'], '5')
        self.assertNotIn('Verified UTC', returned)
        self.assertFalse(replaced['available'])
        self.assertEqual(replaced['Reporting miners'], '—')
        self.assertNotIn('Verified UTC', replaced)
