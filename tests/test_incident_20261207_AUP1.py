"""AUP1 · Failure at the exact transaction boundary before the first drain."""
from incident_updates_common import Update, install


class RestartAndInstall(Update):
    def test_coupure_avant_fermeture_puis_nouvelle_installation(self):
        for frame in ('windows-lifecycle.json', 'linux-lifecycle.json'):
            candidate = self.store.prepare(self.f.client, ['cpu'])
            self.interrupt(candidate)
            with self.assertRaises(install.RecoveryRequired):
                self.store.prepare(self.f.client, ['cpu'])
            recovered = self.store.recover_previous(self.fail, lifecycle_journal=frame)
            self.assertEqual(recovered['inventory_sha256'], self.f.original)
            self.store.require_resolved_transaction()
        retry = self.store.prepare(self.f.client, ['cpu'])
        self.assertTrue(self.store.activate(retry, lambda: True, lambda path: True, self.fail))
        self.assertEqual(self.store.current()['cohort'], retry['cohort'])
