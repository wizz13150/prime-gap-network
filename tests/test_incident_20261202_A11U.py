"""A11U. Reopening an interrupted install must keep the original external Core."""
from contextlib import nullcontext
import json
from pathlib import Path
import unittest
from unittest.mock import patch

from incident_updates_common import stage
import test_windows_component_install as fixture
import horizon_windows_install as native
import horizon_windows_recovery as recovery
import horizon_update_cli as cli


class PowerLoss(Exception):
    pass


class A11U(unittest.TestCase):
    def setUp(self):
        session = fixture.WindowsProfileTests()
        session.setUp()
        self.addCleanup(session.tearDown)
        self.session = session
        self.f = session.fixture
        self.store = self.f.store
        configured = self.f.root / 'user config'
        configured.mkdir()
        session.state['pgn_update_core_runtime_directory'] = configured.as_posix()
        self.path = configured / 'wallet-core.json'
        self.owner = configured / 'wallet-owned.json'
        self.program = self.f.root / 'separate installation' / 'pgn-core.exe'
        self.program.parent.mkdir()
        self.program.write_bytes(b'INERT EXTERNAL BUILD')
        self.digest = stage.sha(self.program.read_bytes())
        self.original = json.dumps(dict(session.profile, executable=str(self.program),
            executable_sha256=self.digest), indent=2).encode()
        self.path.write_bytes(self.original)
        self.owner.write_bytes(json.dumps(dict(genesis_hash=self.f.context['genesis_hash'],
            pid='200', birth='456', executable=str(self.program),
            executable_sha256=self.digest)).encode())
        self.selector = (self.store.root / 'current.json').read_bytes()
        self.handles = []
        self.launches = []

    def interrupt(self, before_retirement):
        def drain(ui, core):
            ui.exited = lambda: True
            if core:
                core.exited = lambda: True

        def stopped(*args, **kwargs):
            raise PowerLoss('interrupted')

        def factory(store, base, activation):
            life = native.WindowsCohortLifecycle(store, base, activation)
            record = life.record
            def snapshot(state, *args):
                record(state, *args)
                if state == 'rebinding_profiles' and before_retirement:
                    stopped()
            life.record = snapshot
            life.launch = stopped
            life.restore_previous = stopped
            return life

        req = dict(base_cohort=str(self.f.base), activation=self.session.activation)
        with patch.object(native, 'graceful_update_drain', drain), \
                patch('subprocess.Popen', side_effect=AssertionError('no live processes')), \
                self.assertRaises(PowerLoss):
            cli._activate(self.store, self.session.candidate, req, factory, 0)
        self.assertEqual(self.owner.exists(), before_retirement)
        self.assertEqual(self.path.read_bytes(), self.original)
        self.assertEqual((self.store.root / 'current.json').read_bytes(), self.selector)
        self.journal = self.store.root / 'windows-lifecycle.json'
        self.frame = self.journal.read_bytes()
        self.assertEqual(json.loads(self.frame)['state'], 'rebinding_profiles')

    def recover(self):
        def handle(pid, image, digest, birth):
            self.handles.append((Path(image), digest))
            item = fixture.FakeProcess(pid, image, digest, birth)
            item.exited = lambda: True
            return item

        def launch(lifecycle, base):
            # Observe the actual configuration that the restored UI would open.
            self.launches.append((base, (lifecycle.core_runtime / 'wallet-core.json').read_bytes()))
            return True

        with patch.object(recovery, 'OwnedWindowsProcess', handle), \
                patch.object(recovery, 'ui_scope_lease', return_value=nullcontext()), \
                patch.object(native.WindowsCohortLifecycle, 'launch', launch), \
                patch('subprocess.Popen', side_effect=AssertionError('no live processes')):
            adapter = recovery.WindowsRecovery(self.store)
            try:
                return self.store.recover_previous(adapter)
            finally:
                adapter.close()

    def verify_recovery(self):
        result = self.recover()
        self.assertEqual(result['cohort'], str(self.f.base))
        self.assertEqual(self.launches, [(self.f.base, self.original)])
        self.assertFalse(self.owner.exists())
        self.assertEqual(self.frame, self.journal.read_bytes())
        core = [row for row in self.handles if row[0].name == 'pgn-core.exe']
        self.assertTrue(core)
        self.assertEqual(set(core), {(self.program, self.digest)})
        self.assertEqual(result, self.recover())
        self.assertEqual(len(self.launches), 1)

    def test_interruption_when_original_external_owner_receipt_still_exists(self):
        self.interrupt(True)
        self.verify_recovery()

    def test_interruption_after_original_external_owner_was_retired(self):
        self.interrupt(False)
        self.verify_recovery()

    def verify_refused(self):
        before = self.path.read_bytes()
        with self.assertRaises(stage.StageError):
            self.recover()
        self.assertEqual(self.launches, [])
        self.assertEqual(self.path.read_bytes(), before)
        self.assertEqual(self.frame, self.journal.read_bytes())
        self.assertEqual((self.store.root / 'current.json').read_bytes(), self.selector)

    def test_same_bytes_at_another_path_do_not_replace_the_original_profile(self):
        self.interrupt(False)
        other = self.program.with_name('another.exe')
        other.write_bytes(self.program.read_bytes())
        value = json.loads(self.original)
        value['executable'] = str(other)
        self.path.write_text(json.dumps(value))
        self.verify_refused()

    def test_changed_bytes_at_same_path_cannot_be_used_for_recovery(self):
        self.interrupt(False)
        self.program.write_bytes(b'INERT DIFFERENT BUILD')
        self.verify_refused()

    def test_external_profile_stays_pinned_without_a_running_core(self):
        self.owner.unlink()
        self.interrupt(False)
        result = self.recover()
        self.assertEqual(result['cohort'], str(self.f.base))
        self.assertEqual(self.launches, [(self.f.base, self.original)])
        self.assertFalse(any(row[0].name == 'pgn-core.exe' for row in self.handles))

    def test_legacy_recovery_uses_the_retained_owner_receipt(self):
        self.interrupt(False)
        frame = json.loads(self.frame)
        frame.pop('external_core', None)
        self.frame = json.dumps(frame).encode()
        self.journal.write_bytes(self.frame)
        self.verify_recovery()

    def test_external_profile_genesis_must_still_match_when_recovering(self):
        self.interrupt(True)
        profile = json.loads(self.original)
        profile['genesis_hash'] = '8' * 64
        self.path.write_text(json.dumps(profile))
        owner = self.owner.read_bytes()
        self.verify_refused()
        self.assertEqual(self.owner.read_bytes(), owner)

    def test_legacy_journal_without_external_owner_cannot_prove_a_changed_profile(self):
        self.owner.unlink()
        self.interrupt(False)
        frame = json.loads(self.frame)
        frame.pop('external_core', None)
        self.frame = json.dumps(frame).encode()
        self.journal.write_bytes(self.frame)
        other = self.program.with_name('another.exe')
        other.write_bytes(self.program.read_bytes())
        value = json.loads(self.original)
        value['executable'] = str(other)
        self.path.write_text(json.dumps(value))
        self.verify_refused()
