"""24 Dec 2026, WIZZ: a launch on a busy disk was given up after 30 s while its controller still started. That
controller kept the card and its suspended child: five more launches were refused, 3 min 30 lost.

Real controllers and inert suspended children; no GPU API, no device."""
from pathlib import Path
from time import monotonic, sleep
from types import SimpleNamespace
from unittest.mock import patch
import os
import sys
import tempfile
import unittest
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src/engine/runtime_host"))
import pgn_detached_worker as detached
import pgn_owned as owned


@unittest.skipUnless(os.name == "nt", "Windows owner")
class SlowLaunch(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.root, self.card = Path(folder.name), "NO-CUDA-TEST-" + uuid.uuid4().hex
        (self.root / "ticket").mkdir()
        program = getattr(sys, "_base_executable", sys.executable)
        self.command = [program, "--state", str(self.root / "ticket/state.bin"),
                        "--stop-file", str(self.root / "ticket/stop.request")]
        self.controllers = []
        popen = detached.subprocess.Popen

        def launched(*args, **options):
            self.controllers.append(popen(*args, **options))
            return self.controllers[-1]
        self.enterContext(patch.object(detached.subprocess, "Popen", launched))
        self.addCleanup(lambda: [c.kill() or c.wait(10) for c in self.controllers if c.poll() is None])

    def launch(self):
        return detached.DetachedWindowsProcess(self.command, dict(os.environ), self.card,
                                               registry_root=self.root / "leases")

    def slow(self):
        """Every wait of the launcher lasts 10 s on its own clock: the controller is slow, and alive."""
        waits = []
        return patch.object(detached, "time", SimpleNamespace(
            monotonic=lambda: monotonic() + 10 * len(waits), sleep=lambda s: (waits.append(s), sleep(s))))

    def card_is_free(self, within):
        until = monotonic() + within
        while True:
            try:
                owned.GpuLease(self.card, self.root / "leases").acquire().release()
                return True
            except RuntimeError:
                if monotonic() > until:
                    return False
                sleep(0.05)

    def test_a_slow_controller_that_lives_is_waited_for(self):
        with self.slow():
            process = self.launch()
        self.assertFalse(self.card_is_free(0), "one owner at a time")
        with self.assertRaises(RuntimeError):
            process.close(force=True)  # its child never ran: an error, as before
        self.assertTrue(self.card_is_free(5))

    def test_a_launch_that_fails_gives_the_card_back_at_once(self):
        birth, asked = owned.windows_birth, []

        def another_child(*args):
            asked.append(birth(*args))
            return asked[-1] if len(asked) == 1 else "0"
        with patch.object(owned, "windows_birth", another_child), self.assertRaisesRegex(RuntimeError, "birth"):
            self.launch()
        self.assertTrue(self.card_is_free(3), "the failed launch still holds the card")
        self.assertIsNotNone(self.controllers[0].poll())

    def test_a_controller_that_dies_is_told_at_once(self):
        self.command[0] = str(self.root / "gone.exe")
        Path(self.command[0]).write_bytes(b"not a program")
        with self.assertRaisesRegex(RuntimeError, "admission failed"):
            self.launch()
        self.assertTrue(self.card_is_free(3))

    def test_a_slow_launcher_that_lives_keeps_its_suspended_child(self):
        """The other side of the same wait: the identity is written on the same slow disk."""
        waits = []

        def slept(seconds):
            waits.append(seconds)
            if len(waits) == 10:
                (self.root / "terminate.request").write_text("enough")
        clock = SimpleNamespace(monotonic=lambda: 10.0 * len(waits), sleep=slept)
        folder = self.root / ("native-owner-" + "a" * 32)
        folder.mkdir()
        self.root = folder
        command = [self.command[0], "--state", str(folder.parent / "state.bin"),
                   "--stop-file", str(folder.parent / "stop.request")]
        detached.atomic(folder / "bootstrap.json", dict(
            token="a" * 32, parent=dict(pid=1, birth="1"), command=command, environment=dict(os.environ),
            gpu_uuid=self.card, registry_root=str(folder.parent / "leases"), cwd=None,
            image_sha256=owned.image_hash(command[0])))
        with patch.object(detached, "time", clock), patch.object(owned, "_recorded_alive", lambda k, T, record: bool(
                record and record.get("pid") == 1)):
            detached.boot_main(folder / "bootstrap.json")
        self.assertEqual(detached.load(folder / "done.json")["error"], "UI cancelled the suspended launch")


if __name__ == "__main__":
    unittest.main()
