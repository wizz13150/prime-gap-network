"""R21. A delayed audit page frames the atlas without cancelling a manual zoom."""
import unittest
from incident_work_views import atlas

DOMAIN = [str(2**67), str(2**95), True]
ACTIVE = ['149999999975000000000', '150000002525000000000', False]
NARROW = ['150000000999000000000', '150000001101000000000', False]


class Framing(unittest.TestCase):
    def test_map_and_audit_page_arrive_in_either_order(self):
        for mode in ('after', 'before'):
            with self.subTest(order=mode):
                frame = atlas()[mode]
                self.assertEqual(frame['initial'][:2], ['', ''])
                self.assertEqual(frame['error'], '')
                self.assertEqual(frame['reply'], DOMAIN if mode == 'after' else ACTIVE)
                self.assertEqual(frame['focused'], ACTIVE)
                self.assertEqual(frame['inside'], ACTIVE)
                self.assertEqual(frame['narrow'], NARROW)
                self.assertNotEqual(frame['manual'], ACTIVE)

    def test_listener_is_never_nested_nor_lost(self):
        for mode, frame in atlas().items():
            with self.subTest(order=mode):
                self.assertEqual(frame['deepest'], 1)
                self.assertGreaterEqual(frame['callsAfterFailure'], 2)

    def test_user_zoom_wins_until_explicit_active_area(self):
        early = atlas()['manual']
        self.assertNotEqual(early['beforePage'], DOMAIN)
        self.assertEqual(early['beforePage'], early['focused'])
        for mode, frame in atlas().items():
            with self.subTest(order=mode):
                self.assertEqual(frame['manual'], frame['later'])
                self.assertEqual(frame['explicit'], ['150999999975000000000', '151000002525000000000', False])
