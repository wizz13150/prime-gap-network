"""AZM1. A new node or an earlier chain with no wallet needs no setup click."""
import unittest
from incident_mode_view import wallet


class AutomaticSetup(unittest.TestCase):
    def test_published_profile_precedes_a_single_automatic_launch(self):
        for mode in ('new', 'existing'):
            with self.subTest(mode=mode):
                view = wallet()[mode]
                self.assertEqual((view['launch'], view['wizard']), (1, 0))
                self.assertTrue(view['published'] and view['suggested'] and view['create'])
                self.assertEqual((view['wallet'], view['ready'], view['state']), ('PGN', True, 'ready'))
                self.assertFalse(view['setup'])
                self.assertEqual(view['retained'], mode == 'existing')

    def test_existing_wallet_requires_explicit_selection(self):
        view = wallet()['occupied']
        self.assertEqual(view['launch'], 0)
        self.assertFalse(view['ready'] or view['published'])
        self.assertTrue(view['older'] and view['retained'] and view['setup'])
        self.assertIn('Open existing', view['reason'])
