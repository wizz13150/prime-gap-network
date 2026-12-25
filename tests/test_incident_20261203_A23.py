"""A23. Real close filter, wallet shutdown callbacks and stop method against inert doubles."""
from pathlib import Path
import json
import subprocess
import tempfile
import unittest

import incident_native


def close_code():
    root = incident_native.ROOT / "src"
    runtime = (root / "wallet/core_runtime.cpp").read_text(encoding="utf-8-sig")
    view = (root / "ui/wallet_core_view.cpp").read_text(encoding="utf-8-sig")
    main = (root / "app/main.cpp").read_text(encoding="utf-8-sig")
    start = "static void stopVerifiedWalletCore(" if "static void stopVerifiedWalletCore(" in view else "void stopWalletCoreForUpdate("
    guard = " struct CoreCloseDrain " if " struct CoreCloseDrain " in main else " struct CoreUpdateDrain "
    code = (Path(__file__).parent / "incident_close_core.cpp").read_text(encoding="utf-8")
    code = code.replace("//@stop", runtime[runtime.index("void CoreRuntime::stop(){"):runtime.index("void CoreRuntime::ensurePeerBootstrap(")])
    end = runtime.index("if(onStopped)onStopped();", runtime.index("bool CoreRuntime::processAlive()"))
    code = code.replace("//@release", runtime[runtime.rindex("if(ownershipLock_)",0,end):end+len("if(onStopped)onStopped();")])
    code = code.replace("//@view", view[view.index(start):view.index("void readWalletSigningIdentity(")])
    # The limits of the close, short here: a minute for the stop, thirty seconds for a start, ten minutes for a chain being read.
    for real, short in (("timer->start(60000)", "timer->start(3500)"), ("600000:30000", "5000:300")):
        code = code.replace(real, short)
    code = code.replace("//@guard", main[main.index(guard):main.index(" updateOwned=[", main.index(guard))])
    return code


class CloseOwned(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        home = Path(temp.name)
        source = home / "close.cpp"
        source.write_text(close_code(), encoding="utf-8")
        cls.exe, cls.env = incident_native.build(source, home)

    def exercise(self, mode):
        result = subprocess.run([self.exe, mode], cwd=self.exe.parent, env=self.env,
                                check=True, timeout=15, capture_output=True)
        data = json.loads(result.stdout)
        self.assertTrue(data["external_preserved"], data)
        self.assertTrue(data["closed"], data)
        self.assertFalse(data["early"], data)
        self.assertTrue(data["reopened"], data)
        return data

    def test_normal_close_only_after_owned_exit(self):
        data = self.exercise("owned")
        self.assertEqual((data["stops"], data["callbacks"]), (1, 1))

    def test_close_during_ownership_verification(self):
        data = self.exercise("launch")
        self.assertTrue(data["held_until_verified"])
        self.assertEqual((data["stops"], data["callbacks"]), (1, 1))

    def test_busy_node_is_asked_again(self):
        # 23 Dec 2026: asked once only, a node with every worker taken left Horizon open for 30 seconds.
        data = self.exercise("busy")
        self.assertEqual((data["busy"], data["stops"], data["callbacks"]), (2, 1, 1))

    def test_a_node_that_writes_its_chain_is_waited_for(self):
        # The stop was accepted: past the minute Horizon stayed open and said "Retry closing" on a node that was leaving.
        data = self.exercise("slow")
        self.assertEqual((data["stops"], data["callbacks"]), (1, 1))

    def test_a_node_that_reads_its_chain_is_waited_for(self):
        data = self.exercise("reading")
        self.assertTrue(data["held_until_verified"])
        self.assertEqual((data["stops"], data["callbacks"]), (1, 1))

    def test_external_only_no_stop(self):
        for mode in ("remote", "unattached"):
            with self.subTest(mode=mode):
                data = self.exercise(mode)
                self.assertEqual((data["stops"], data["callbacks"]), (0, 0))
