import json

from incident_updates_common import Update
from incident_updates_probe import run_probe


class AUP8(Update):
    def test_two_restarts_after_a_failed_activation(self):
        candidate = self.store.prepare(self.f.client, ['cpu'])
        failed = self.store.activate(candidate, lambda: True, lambda path: False, lambda *args: True)
        self.assertFalse(failed)
        entry = json.loads((self.store.root / 'transaction.json').read_bytes())
        self.assertTrue(entry['restoration_completed'])
        shown, silent = run_probe('aux', attempts=[entry, entry])
        self.assertEqual(shown['title'], 'Update not installed')
        self.assertIn('previous version', shown['text'])
        self.assertFalse(silent['text'])
        self.assertEqual(shown['button'], 'Download selected')
