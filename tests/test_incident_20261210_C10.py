"""C10. Foreign files beside the engine must not change the selected cohort."""
from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import sys
from unittest.mock import patch

from incident_updates_common import Update, install, stage
import horizon_update_cli as cli


def tree(root):
    return {p.relative_to(root).as_posix():p.read_bytes() for p in root.rglob('*') if p.is_file()}


class C10(Update):
    def setUp(self):
        super().setUp()
        f = self.f
        self.original = tree(f.base)
        self.pointer = (self.store.root / 'current.json').read_bytes()
        self.user = tree(f.user)
        self.extra = (f.base / install.primary_programs('windows-x86_64')['gpu']).with_name('timeout status 503.txt')
        self.extra.write_bytes(b'private local notes')
        self.addCleanup(self.extra.unlink, missing_ok=True)
        self.blocked = tree(f.base)

    def verify_unchanged(self):
        self.assertEqual(tree(self.f.base), self.blocked)
        self.assertEqual(tree(self.f.user), self.user)
        self.assertEqual((self.store.root / 'current.json').read_bytes(), self.pointer)
        self.assertFalse((self.store.root / 'transaction.json').exists())
        self.assertFalse((self.store.root / 'cohorts').exists())

    def check_detail(self, text):
        self.assertTrue(text.startswith('Undeclared cohort files:'), text)
        self.assertIn('move these files out of', text)
        self.assertIn(self.extra.relative_to(self.f.base).as_posix().casefold(), text.casefold())
        self.assertIn('install the update again', text)

    def repair(self):
        moved = self.f.root / self.extra.name
        self.extra.rename(moved)
        self.assertEqual(moved.read_bytes(), b'private local notes')
        self.assertEqual(tree(self.f.base), self.original)

    def test_first_prepare_install_names_nested_file_without_creating_a_selector(self):
        f = self.f
        setup = f.root / 'separate-setup'
        repo = cli.REPOSITORIES['testnet']
        context = dict(f.context, genesis_hash=repo['genesis_hash'],
                       compatibility_set=repo['compatibility_set'])
        request = dict(schema='PGN_UPDATE_REQUEST_V1', action='prepare_install',
                       base_cohort=str(f.base), installation_store=str(setup),
                       cache=str(f.root / 'catalogue'), selected=['cpu'], context=context)
        raw = io.TextIOWrapper(io.BytesIO(json.dumps(request).encode()))
        output = io.StringIO()
        with raw, patch.object(sys, 'stdin', raw), patch.object(sys, 'argv', ['helper']), \
                patch.object(cli.AuthenticatedUpdates, '_updater', side_effect=AssertionError('unexpected fetch')) as fetch, \
                redirect_stdout(output):
            self.assertEqual(cli.main(), 1)
        fetch.assert_not_called()
        result = json.loads(output.getvalue())
        self.assertEqual(result['schema'], 'PGN_UPDATE_HELPER_ERROR_V1')
        self.assertFalse(result['installation_performed'] or result['installation_committed'])
        self.check_detail(result['error'])
        self.verify_unchanged()
        self.assertFalse(setup.exists())
        self.repair()
        actual, digest = stage.context_from_bytes(json.dumps(context).encode())
        created = install.CohortStore.initialize(setup, f.base, actual, digest, running_base=f.base)
        self.assertEqual(created.current()['cohort'], str(f.base))

    def test_existing_cohort_refuses_then_prepares_once_after_manual_removal(self):
        f = self.f
        with self.assertRaises(stage.StageError) as refusal:
            self.store.prepare(f.client, ['cpu'])
        self.check_detail(str(refusal.exception))
        self.verify_unchanged()
        self.repair()
        # The repository's inert staged-bundle fixture isolates preparation from TUF.
        candidate = self.store.prepare(f.client, ['cpu'])
        self.assertEqual(self.store.prepare(f.client, ['cpu']), candidate)
        self.assertEqual((self.store.root / 'current.json').read_bytes(), self.pointer)
        self.assertEqual(tree(f.base), self.original)
        self.assertEqual(tree(f.user), self.user)
        cohort = Path(candidate['cohort'])
        self.assertNotIn(self.extra.relative_to(f.base).as_posix(), tree(cohort))
        manifest = install.inventory(cohort)[0]
        self.assertEqual(next(c['version'] for c in manifest['components'] if c['id'] == 'cpu'), '2.0.0')
