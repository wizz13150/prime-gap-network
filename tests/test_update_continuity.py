"""Faults at the updater's transaction, profile, inventory and CLI boundaries.
Uses only inert code, private temporary directories and fake processes.
"""
from pathlib import Path
import json
import sys
import unittest
from unittest.mock import patch
ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "src/update")]
import horizon_update_cli as cli
import horizon_component_install as install
import horizon_cohort_recovery as recovery
import test_component_install as fixtures
import test_update_kept_download as kept
import test_windows_component_install as windows


class ContinuityTests(unittest.TestCase):
    setUp = fixtures.InstallTests.setUp
    tearDown = fixtures.InstallTests.tearDown

    def test_interrupted_first_selection_is_retryable(self):
        root = self.root / "first-install"
        args = root, self.base, self.context, self.context_sha
        with patch.object(install, "_write", side_effect=OSError("interrupted selector")):
            with self.assertRaisesRegex(OSError, "interrupted selector"):
                install.CohortStore.initialize(*args)
        self.assertFalse(root.exists(), "Published an installation with no selector")
        self.assertEqual(install.CohortStore.initialize(*args).current()["cohort"], str(self.base))

    def test_unreadable_subtree_is_not_a_complete_inventory(self):
        walk = install.os.walk
        def partial(root, *, onerror=None, **kw):
            yield from walk(root, **kw)
            if onerror:
                onerror(PermissionError("cannot scan a directory"))
        with patch.object(install.os, "walk", partial):
            with self.assertRaisesRegex(PermissionError, "cannot scan"):
                install.inventory(self.base)

    def test_duplicate_case_folded_entry_is_not_ignored(self):
        duplicate = self.base / 'COMPONENTS.JSON'
        if not duplicate.exists():
            duplicate.write_bytes((self.base / 'components.json').read_bytes())
            try:
                with self.assertRaisesRegex(ValueError, 'cohort files'):
                    install.inventory(self.base)
            finally:
                duplicate.unlink()
            return
        walk = install.os.walk
        def alias(root, **kw):
            for path, dirs, names in walk(root, **kw):
                if Path(path) == self.base:
                    names.append("COMPONENTS.JSON")
                yield path, dirs, names
        with patch.object(install.os, "walk", alias):
            with self.assertRaisesRegex(ValueError, "cohort files"):
                install.inventory(self.base)

    def test_repeated_activation_cannot_reuse_old_lifecycle(self):
        candidate = self.store.prepare(self.client, ["cpu"])
        frame = self.store.root / "windows-lifecycle.json"
        journal = self.store.root / "transaction.json"
        def refused():
            saved = json.loads(journal.read_bytes())
            install._write(frame, dict(before=saved["before"],
                activation_id=saved.get("activation_id"), state="previous_restored"))
            return False
        self.assertFalse(self.store.activate(candidate, refused, None, lambda *args: None))
        old = frame.read_bytes()
        write = install._write
        def cut(path, value):
            write(path, value)
            if path == journal and value["state"] == "prepared":
                raise OSError("cut before the next drain")
        with patch.object(install, "_write", cut):
            with self.assertRaisesRegex(OSError, "cut before"):
                self.store.activate(candidate, self.fail, None, None)
        self.store.recover_previous(lambda *args: self.fail("Replayed an earlier shutdown"),
                                    lifecycle_journal=frame.name)
        self.assertEqual(frame.read_bytes(), old)
        self.assertEqual(self.store.current()["sequence"], candidate["sequence"])
        self.store.require_resolved_transaction()


class LifecycleTests(unittest.TestCase):
    setUp = windows.WindowsProfileTests.setUp
    tearDown = windows.WindowsProfileTests.tearDown
    lifecycle = windows.WindowsProfileTests.lifecycle

    def test_incomplete_profile_write_does_not_prevent_verified_restore(self):
        life = self.lifecycle()
        self.addCleanup(life.close)
        path = self.runtime / "worker-stream.json"
        pending = path.with_name(path.name + ".update-restore.pending")
        pending.write_bytes(b"partial")
        life.rebind_profiles(Path(self.candidate["cohort"]))
        self.assertNotEqual(path.read_bytes(), self.backup[path])
        try:
            life.restore_profiles()
        except ValueError as error:
            self.fail(str(error))
        self.assertEqual(path.read_bytes(), self.backup[path])
        self.assertEqual(pending.read_bytes(), b"partial")

    def test_still_closing_cannot_be_recorded_as_restored(self):
        life = self.lifecycle()
        self.addCleanup(life.close)
        life.closing_wait = 0
        store = self.fixture.store
        with patch.object(windows.native, "graceful_update_drain",
                          side_effect=windows.DrainDeadlineError("still closing")), \
             patch.object(life, "launch") as launch:
            with self.assertRaises(windows.DrainDeadlineError):
                store.activate(self.candidate, life.drain, life.start_and_verify, life.restore_previous)
        launch.assert_not_called()
        self.assertFalse(json.loads((store.root / "transaction.json").read_bytes())["restoration_completed"])
        with self.assertRaises(install.RecoveryRequired):
            store.require_resolved_transaction()

    def test_native_recovery_rejects_another_attempt_from_same_base(self):
        store = self.fixture.store
        life = self.lifecycle()
        self.addCleanup(life.close)
        class Adapter(recovery.NativeRecovery):
            lifecycle_class = type(life)
        def cut():
            life.record("draining")
            raise RuntimeError("cut")
        with self.assertRaisesRegex(RuntimeError, "cut"):
            store.activate(self.candidate, cut, None, lambda *args: None)
        original = json.loads(life.journal.read_bytes())
        Adapter(store).close()
        install._write(life.journal, dict(original, activation_id="f" * 32))
        with self.assertRaisesRegex(ValueError, "matching native recovery"):
            Adapter(store)


class LinuxDispatchTests(unittest.TestCase):
    setUp = kept.KeptDownloadTests.setUp
    install_request = kept.KeptDownloadTests.install_request
    run_request = kept.KeptDownloadTests.run_request

    def test_linux_restart_requests_kept_evidence_before_a_refresh(self):
        # Isolate dispatch from Linux executable bits. Cryptographic acceptance
        # and platform-specific inventory are exercised separately.
        candidate = dict(cohort=str(self.store / "candidate"), inventory_sha256="5"*64, sequence=2, selected=["cpu"])
        request = self.install_request(candidate)
        request["context"]["platform"] = "linux-x86_64"
        offline = kept.Offline()
        with patch.object(cli.CohortStore, "initialize") as init, \
             patch.object(cli, "_activate", return_value=True) as activate:
            store = init.return_value
            store.reuse_prepared_install.return_value = candidate
            store.commit_warning = ""
            try:
                result = self.run_request(request, offline)
            except kept.DownloadError:
                self.fail("Linux restart contacted the server before reading the kept preparation")
        self.assertTrue(result["installation_committed"])
        self.assertEqual(offline.urls, [])
        self.assertIs(activate.call_args.args[1], candidate)
        store.reuse_prepared_install.assert_called_once()


if __name__ == "__main__":
    unittest.main()
