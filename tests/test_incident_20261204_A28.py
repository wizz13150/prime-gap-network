"""A28. Two fresh readers project a bound social label in Chat and on the leaderboard."""
import unittest
from incident_profile_identity import readings


class A28(unittest.TestCase):
    def test_both_fresh_readers_agree_on_the_same_packet_only(self):
        observed = readings()['acceptedRestart']
        self.assertTrue(observed['bound'])
        self.assertEqual(observed['observed'], 'OrioleTest')
        self.assertEqual(observed['projection'][0::3], [True, True])

    def test_wrong_genesis_or_replaced_anchor_grants_no_name(self):
        projections = readings()['acceptedRestart']['projection']
        self.assertEqual(projections[1::3], [True, True])
        self.assertEqual(projections[2::3], [True, True])
