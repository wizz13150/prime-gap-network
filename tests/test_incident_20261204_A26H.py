"""A26H. Wallet captions distinguish a zero from missing data, and never wait for a block to say the power."""
import unittest
from incident_mining_screen import readings


class WalletRate(unittest.TestCase):
    def test_the_power_is_the_one_of_the_cards_whatever_the_block_brings(self):
        rates = readings('rates')['rates']
        self.assertEqual('2 Tpos/s', rates['normal'].replace('\u2248 ', ''))
        self.assertEqual('0 pos/s', rates['nobody'])

    def test_an_absent_reading_never_becomes_zero(self):
        rates = readings('rates')['rates']
        for key in ('unread', 'null'):
            with self.subTest(key=key):
                self.assertIn('no reading', rates[key])
                self.assertNotIn('0 pos/s', rates[key])
