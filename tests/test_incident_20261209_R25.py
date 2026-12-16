"""R25. First ranking load, including an identity that arrives after navigation."""
import unittest

from incident_display_paths import rankings


class FirstRanking(unittest.TestCase):
    def assert_period(self, stage, today, positions):
        self.assertTrue(stage['visible'])
        self.assertEqual((stage['today'], stage['total']), (today, not today))
        self.assertEqual(len(stage['rows']), 1)
        row = stage['rows'][0]
        self.assertEqual(row[0], '1' * 64)
        self.assertIn('AsterTest', row[1])
        self.assertEqual(row[2:7], [positions, '2', '2', '1', '79'])

    def test_automatic_ranking_equals_explicit_total_after_today(self):
        for order, page in rankings().items():
            with self.subTest(order=order):
                self.assert_period(page['today'], True, '11')
                self.assert_period(page['manual'], False, '29')
                self.assertGreater(page['readBeforeClick'], 0)
                self.assert_period(page['automatic'], False, '29')
                self.assertEqual(page['automatic'], page['manual'])

    def test_delayed_reply_and_preloaded_page(self):
        pages = rankings()
        for order in ['before', 'after']:
            self.assertEqual(pages[order]['waiting']['rows'], [])
            self.assert_period(pages[order]['automatic'], False, '29')
        self.assertGreater(pages['preload']['beforeOpen'], 0)
        self.assert_period(pages['preload']['waiting'], False, '29')
