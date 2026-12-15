import json

from incident_updates_common import Update
from incident_updates_probe import run_probe


class AUP3(Update):
    def test_retry_only_while_recovery_is_pending(self):
        journal = self.store.root / 'transaction.json'
        candidate = self.store.prepare(self.f.client, ['cpu'])
        self.interrupt(candidate)
        before = json.loads(journal.read_bytes())
        self.store.recover_previous(lambda *args: True)
        self.store.require_resolved_transaction()
        restored = json.loads(journal.read_bytes())
        retry, normal, next_open = run_probe('aux', attempts=[before, restored, restored])
        self.assertEqual(retry['button'], 'Retry update')
        self.assertTrue(retry['hidden'] and retry['enabled'])
        self.assertTrue(retry['status'])
        self.assertEqual(normal['button'], 'Download selected')
        self.assertEqual(next_open['button'], normal['button'])
