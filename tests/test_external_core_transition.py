"""A11U. Compare the prepared Core, the one seen at drain and each attempted startup."""
from contextlib import nullcontext
import json
from pathlib import Path
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import zipfile

import test_incident_20261202_A11U as base
from incident_updates_common import stage
import horizon_update_cli as cli
import horizon_windows_install as native
import horizon_windows_recovery as recovery


class CoreTransition(unittest.TestCase):
    def setUp(self):
        self.enterContext(patch("subprocess.Popen", side_effect=self.start))
        base.A11U.setUp(self)
        self.owner.unlink()  # No running Core.
        self.session.state["pgn_core_link_state"] = "ready"
        self.previous = self.f.base / native.WindowsCohortLifecycle.core_relative
        self.candidate = self.session.candidate
        self.starts = []

    def start(self, *args, executable, **kwargs):
        self.starts.append((Path(executable).parent, self.path.read_bytes() if self.path.exists() else None))
        return SimpleNamespace(pid=300 + len(self.starts))


    def prepare_distinct_core(self):
        # The default Windows fixture changes only the CPU package. Carry
        # different inert PE bytes so a path-only repair cannot pass.
        data = self.previous.read_bytes() + b"CORE TRANSITION"
        name = "payload/core/" + native.WindowsCohortLifecycle.core_relative
        row = dict(path=name, bytes=len(data), sha256=stage.sha(data))
        part = dict(self.f.manifest["components"][0], id="core", primary=name, files=[row])
        manifest = dict(self.f.manifest, bundle_id="qa.core-transition", sequence=3, components=[part])
        bundle = self.f.root / "core-transition.zip"
        with zipfile.ZipFile(bundle, "w") as archive:
            archive.writestr("component-bundle.json", json.dumps(manifest))
            archive.writestr(name, data)
        folder, plan = stage.stage_bundle(bundle, stage.sha(bundle.read_bytes()), self.f.context,
                                          self.f.context_sha, self.f.cache, ["core"])
        self.f.receipt.update(stage=str(folder), manifest_sha256=plan["manifest_sha256"], selection=["core"])
        self.candidate = self.store.prepare(self.f.client, ["core"])
        self.proposed = Path(self.candidate["cohort"]) / native.WindowsCohortLifecycle.core_relative
        self.assertNotEqual(self.previous.read_bytes(), self.proposed.read_bytes())

    def activate(self, during_drain=None, *, failure=None):
        def drain(ui, core):
            self.assertIsNone(core)
            ui.exited = lambda: True
            if during_drain is not None and ui.pid == 100:
                during_drain()

        def factory(store, previous, activation):
            life = native.WindowsCohortLifecycle(store, previous, activation)
            if failure is not None:
                record = life.record

                def snapshot(state, *args):
                    record(state, *args)
                    if state == "verifying_startup" and life.new_ui.executable.parent == Path(self.candidate["cohort"]):
                        self.assertFalse(self.path.exists())
                        self.path.write_bytes(self.created)
                        raise failure("candidate stopped after first configuration")

                life.record = snapshot
                if failure is base.PowerLoss:
                    def unplugged(*args):
                        raise base.PowerLoss("no in-process rollback after power loss")
                    life.restore_previous = unplugged
            return life

        request = dict(base_cohort=str(self.f.base), activation=self.session.activation)
        with patch.object(native, "graceful_update_drain", drain):
            return cli._activate(self.store, self.candidate, request, factory, 0)

    @staticmethod
    def profile(value, program):
        return dict(value, executable=str(program), executable_sha256=stage.sha(program.read_bytes()))

    def check_rejected(self, change):
        before = self.path.read_bytes() if self.path.exists() else None
        with self.assertRaises((stage.StageError, RuntimeError, FileNotFoundError)):
            self.activate(change)
        self.assertEqual((self.store.root / "current.json").read_bytes(), self.selector)
        # A rollback may only restart the original UI with its verified configuration.
        for root, observed in self.starts:
            self.assertEqual(root, self.f.base)
            self.assertEqual(observed, before)
            if observed is not None:
                value = json.loads(observed)
                self.assertEqual(stage.sha(Path(value["executable"]).read_bytes()), value["executable_sha256"])

    def test_absent_profile_cannot_become_external_during_shutdown(self):
        self.path.unlink()
        self.check_rejected(lambda: self.path.write_bytes(self.original))

    def test_stopped_bundled_core_cannot_become_external_during_shutdown(self):
        self.path.write_text(json.dumps(self.profile(self.session.profile, self.previous)))
        self.check_rejected(lambda: self.path.write_bytes(self.original))

    def test_stopped_external_profile_cannot_disappear_during_shutdown(self):
        self.check_rejected(self.path.unlink)

    def test_rollback_does_not_follow_same_bytes_under_another_name(self):
        other = self.program.with_name("another.exe")
        other.write_bytes(self.program.read_bytes())
        changed = self.profile(self.session.profile, other)
        self.check_rejected(lambda: self.path.write_text(json.dumps(changed)))

    def test_rollback_does_not_follow_changed_bytes_and_matching_new_profile(self):
        def replace_program():
            self.program.write_bytes(b"DIFFERENT INERT BUILD")
            self.path.write_text(json.dumps(self.profile(self.session.profile, self.program)))
        self.check_rejected(replace_program)

    def test_unchanged_absent_profile_can_stay_absent(self):
        self.path.unlink()
        self.assertTrue(self.activate())
        self.assertEqual(self.starts, [(Path(self.candidate["cohort"]), None)])

    def test_stopped_bundled_core_is_rebound_to_the_candidate(self):
        self.path.write_text(json.dumps(self.profile(self.session.profile, self.previous)))
        self.assertTrue(self.activate())
        root, raw = self.starts[0]
        self.assertEqual(root, Path(self.candidate["cohort"]))
        self.assertEqual(json.loads(raw), self.profile(self.session.profile,
                                                       root / native.WindowsCohortLifecycle.core_relative))

    def recover(self):
        def stopped(pid, program, digest, birth):
            handle = base.fixture.FakeProcess(pid, program, digest, birth)
            handle.exited = lambda: True
            return handle

        with patch.object(recovery, "OwnedWindowsProcess", stopped), \
                patch.object(recovery, "ui_scope_lease", return_value=nullcontext()):
            adapter = recovery.WindowsRecovery(self.store)
            try:
                return self.store.recover_previous(adapter)
            finally:
                adapter.close()

    def create_first_profile(self, failure):
        self.path.unlink()
        self.prepare_distinct_core()
        settings = dict(self.session.profile, wallet="New-wallet", data_directory=str(self.f.user / "new data"),
                        rpc_port=2244, user_selected_directory=True)
        self.created = json.dumps(self.profile(settings, self.proposed), indent=2).encode()
        with self.assertRaises(failure):
            self.activate(failure=failure)
        self.assertEqual(self.starts[0], (Path(self.candidate["cohort"]), None))
        self.assertEqual((self.store.root / "current.json").read_bytes(), self.selector)

    def check_restored(self):
        self.assertEqual(len(self.starts), 2)
        root, raw = self.starts[-1]
        self.assertEqual(root, self.f.base)
        expected = self.profile(json.loads(self.created), self.previous)
        self.assertEqual(json.loads(raw), expected)
        self.assertEqual(json.loads(self.path.read_bytes()), expected)

    def test_first_profile_after_power_loss_keeps_data_and_rebinds_only_the_binary(self):
        self.create_first_profile(base.PowerLoss)
        self.assertEqual(self.path.read_bytes(), self.created)
        result = self.recover()
        self.assertEqual(result["cohort"], str(self.f.base))
        self.check_restored()
        self.assertEqual(self.recover(), result)
        self.assertEqual(len(self.starts), 2)

    def test_first_profile_on_immediate_rollback_keeps_data_and_rebinds_only_the_binary(self):
        self.create_first_profile(stage.StageError)
        self.check_restored()

    def test_first_profile_with_wrong_candidate_digest_stays_for_review(self):
        self.create_first_profile(base.PowerLoss)
        invalid = json.dumps(dict(json.loads(self.created), executable_sha256="7" * 64)).encode()
        self.path.write_bytes(invalid)
        with self.assertRaises(stage.StageError):
            self.recover()
        self.assertEqual(len(self.starts), 1)
        self.assertEqual(self.path.read_bytes(), invalid)
