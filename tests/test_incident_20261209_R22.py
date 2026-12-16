"""R22. Hosted Number Lens boot. Parser and CSS state, not a WebView pixel test."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

import incident_native as native


class NumberLensBoot(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as folder:
            script = Path(__file__).with_name('incident_lens_boot.cjs').resolve()
            data = subprocess.check_output(['node', script, native.ROOT/'assets/number-lens.html'],
                                           cwd=folder, timeout=20)
        cls.frames = json.loads(data)

    def test_only_the_new_rail_is_available_when_the_shell_becomes_visible(self):
        frames = self.frames['embedded']
        for moment in ('firstMarkup', 'waiting', 'hostReady', 'railReady'):
            with self.subTest(moment=moment):
                self.assertEqual(frames[moment], dict(hidden=True, title=False, topTabs=False,
                                                     legacyTabs=False, rail=False))
        self.assertEqual(frames['parsed'], dict(hidden=False, title=False, topTabs=False,
                                                 legacyTabs=False, rail=True))

    def test_standalone_is_preserved_and_removing_the_boot_guard_exposes_both_tabs(self):
        for case in ('prior', 'standalone'):
            frame = self.frames[case]['waiting']
            self.assertTrue(frame['title'] and frame['topTabs'] and frame['legacyTabs'])
        self.assertTrue(self.frames['standalone']['parsed']['title'])
        self.assertFalse(self.frames['prior']['parsed']['title'])
