"""A26H. Wallet captions distinguish a zero from missing data, and never wait for a block to say the power."""
import unittest
from incident_mining_screen import readings


class WalletRate(unittest.TestCase):
    def test_the_power_is_the_one_of_the_cards_whatever_the_block_brings(self):
        rates = readings('rates')['rates']
        for key in ('normal', 'zero', 'missing'):  # the reports of the last block: some, none, not told
            self.assertIn('Network power 2 Tpos/s', rates[key])
            self.assertIn('last block 4 Dec 21:15 UTC', rates[key])
            self.assertNotIn('unavailable', rates[key])
        self.assertIn('Network power 0 pos/s', rates['nobody'])

    def test_an_absent_reading_or_timestamp_never_becomes_zero(self):
        rates = readings('rates')['rates']
        for key in ('unread', 'null'):
            with self.subTest(key=key):
                self.assertIn('Network power no reading', rates[key])
                self.assertNotIn('0 pos/s', rates[key])
        self.assertNotIn('last block', rates['undated'])
