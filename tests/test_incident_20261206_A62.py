"""Two synthetic installation paths. The current profile code handles all relaunches."""
import unittest

from incident_updates_probe import run_probe


class A62(unittest.TestCase):
    def test_import_copy_and_persist_across_three_installations(self):
        history = run_probe('aux', versions=True)
        self.assertEqual(len(history), 6)
        for group in (history[:3], history[3:]):
            self.assertEqual([x['version'] for x in group], ['58', '62', '63'])
            self.assertTrue(group[0]['binding'])
            self.assertEqual(len({x['binding'] for x in group}), 1)
            for x in group:
                self.assertEqual(x['public'], 'Example')
                self.assertTrue(x['exported'])
        self.assertNotEqual(history[0]['binding'], history[3]['binding'])
