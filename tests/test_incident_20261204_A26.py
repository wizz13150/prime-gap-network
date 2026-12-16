"""A26. The original Gold remains a discovery when the next search starts."""
import unittest
from incident_mining_screen import readings


class GoldHistory(unittest.TestCase):
    def test_rollover_replay_and_audit_keep_one_historical_gold(self):
        history = readings()['history']
        self.assertEqual(history['before']['gold'], '1')
        self.assertEqual(history['current']['gold'], '0')
        self.assertEqual(history['current']['best'], [])
        self.assertEqual(history['after']['gold'], '1')
        self.assertEqual(history['after']['observed'], '1')
        self.assertEqual(history['after'], history['before'])
        self.assertEqual(history['reloaded'], history['after'])

    def test_history_keeps_original_ticket_and_target_even_after_reopening(self):
        history = readings()['history']
        for moment in ('after', 'reloaded'):
            for table in ('best', 'recent'):
                with self.subTest(moment=moment, table=table):
                    row, = history[moment][table]
                    self.assertEqual((row['lower_prime'], row['gap']), ('150000000000000000001', 1400))
                    self.assertEqual(row['target_merit'], 28.5)
                    self.assertGreater(float(row['merit']), row['target_merit'])
                    self.assertLess(float(row['merit']), 31)  # next ticket's target
                    self.assertEqual(row.get('ticket_id'), 'a' * 64)
