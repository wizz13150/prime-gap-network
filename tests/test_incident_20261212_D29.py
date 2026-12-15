"""D29 · 06, same base twice, old process receipt still present."""
import json
import unittest
from incident_updates_common import Update, install


class PreviousAttempt(Update):
    def setUp(self):
        super().setUp()
        frame = self.store.root / 'windows-lifecycle.json'
        candidate = self.store.prepare(self.f.client, ['cpu'])

        def refused():
            saved = json.loads((self.store.root / 'transaction.json').read_bytes())
            install._write(frame, dict(before=saved['before'], activation_id=saved.get('activation_id'),
                                       state='previous_restored'))
            return False

        self.assertFalse(self.store.activate(candidate, refused, None, lambda *args: None))
        stale = frame.read_bytes()
        self.interrupt(candidate)
        self.calls = []
        self.store.recover_previous(lambda *args: self.calls.append(args) is None,
                                    lifecycle_journal=frame.name)
        self.assertEqual(frame.read_bytes(), stale)
        self.store.require_resolved_transaction()

    @unittest.expectedFailure
    def test_defaut_ouvert_d29_pas_de_rejeu_du_premier_arret(self):
        self.assertEqual(self.calls, [], 'Old lifecycle replayed despite no second shutdown')
