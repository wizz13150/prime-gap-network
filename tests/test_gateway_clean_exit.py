"""The gateway process ends with its own code while its daemon threads still write to the log (GX, 11 Dec 2026).

benxy (Ubuntu): when the Light Miner's key was created, the gateway stopped to restart and Python aborted on the
log's lock ("_enter_buffered_busy", SIGABRT, own_gateway_exit code 6): Horizon counted its own restart as a failure.
"""
from pathlib import Path
import subprocess
import sys
import unittest

P = Path(__file__).resolve().parents[1]
DRIVER = r"""
import sys, threading, types
sys.path[:0] = [r"{gold}", r"{protocol}", r"{host}"]
def serve(argv):
    def chatter():
        while True:
            sys.stderr.write("relay thread still logging " * 64 + "\n")
    for _ in range(8):
        threading.Thread(target=chatter, daemon=True).start()
    return {code}
sys.modules["gold_gateway_server"] = types.SimpleNamespace(main=serve)
import desktop_light_worker
sys.argv = ["pgn-light-worker", "--serve-gold"]
raise SystemExit(desktop_light_worker.main())
"""


class GatewayCleanExit(unittest.TestCase):
    def run_gateway(self, code):
        driver = DRIVER.format(gold=P / "src/engine/gold", protocol=P / "src/protocol",
                               host=P / "src/engine/runtime_host", code=code)
        return subprocess.run([sys.executable, "-c", driver], capture_output=True, timeout=120)

    def test_stop_while_threads_log_ends_with_its_code(self):
        for code in (0, 3):
            for _ in range(5):
                result = self.run_gateway(code)
                self.assertEqual(code, result.returncode, result.stderr[-400:])
                self.assertNotIn(b"Fatal Python error", result.stderr)


if __name__ == "__main__":
    unittest.main()
