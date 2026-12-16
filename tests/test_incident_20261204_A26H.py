"""A26H. Wallet captions distinguish a timestamped zero from missing data."""
import unittest
from incident_mining_screen import readings


class WalletRate(unittest.TestCase):
    def test_zero_is_a_dated_reading(self):
        rates = readings()['rates']
        for key in ('normal', 'zero'):
            self.assertIn('through 4 Dec 21:15 UTC', rates[key])
            self.assertNotIn('unavailable', rates[key])
        self.assertIn('No positions reported', rates['zero'])
        self.assertNotIn('No positions reported', rates['normal'])

    def test_an_absent_count_or_timestamp_never_becomes_zero(self):
        for key in ('missing', 'undated'):
            with self.subTest(key=key):
                caption = readings()['rates'][key]
                self.assertIn('Chain hashrate unavailable', caption)
                self.assertNotIn('No positions reported', caption)
                self.assertNotIn('through', caption)
