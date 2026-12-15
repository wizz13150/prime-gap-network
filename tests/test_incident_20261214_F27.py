"""Real Linux renderer timer, error callback and successful refresh at H318."""
import unittest
from incident_updates_probe import run_probe


class F27(unittest.TestCase):
    def setUp(self):
        hidden, self.final = run_probe('surface', timeout=True)
        self.assertEqual(hidden['delay'], 20000)
        self.assertIn('did not become ready', hidden['renderer'])
        self.assertEqual(hidden['animation'], hidden['renderer'])
        self.assertEqual(self.final['height'], 318)
        self.assertTrue(self.final['ready'] and self.final['frame'])
        self.assertEqual(self.final['renders'], 1)

    @unittest.expectedFailure
    def test_defaut_ouvert_f27_successful_refresh_should_clear_old_surface_error(self):
        self.assertEqual((self.final['animation'], self.final['renderer']), ('', ''))
