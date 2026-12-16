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
import io, os, sys, threading, types
sys.path[:0] = [r"{gold}", r"{protocol}", r"{host}"]
def serve(argv):
    print("PGN_OWNED_WORK_READY_V1", flush=True)
    ready = threading.Barrier(9)
    first = threading.Event()
    stalled = {stalled}
    if stalled:
        class SlowLog(io.RawIOBase):
            def writable(self):
                return True

            def write(self, data):
                # Hold a real BufferedWriter lock across the gateway's return.
                # A hang cannot create unbounded output. If shutdown needs that
                # lock, the release marker will make the regression visible.
                if not first.is_set():
                    first.set()
                    threading.Event().wait(3)
                    os.write(2, b"slow log released before exit\n")
                return os.write(2, data)

        sys.stderr = io.TextIOWrapper(io.BufferedWriter(SlowLog()), encoding="utf-8", line_buffering=True)

    def chatter():
        ready.wait()
        # At most 128 log lines across the eight writers, even if exit hangs.
        for _ in range(16):
            sys.stderr.write("relay thread still logging " * 64 + "\n")
            if not stalled:
                first.set()

    for _ in range(8):
        threading.Thread(target=chatter, daemon=True).start()
    ready.wait()
    if not first.wait(5):
        raise RuntimeError("No concurrent relay write")
    os.write(1, b"gateway returned\n")
    return {code}
sys.modules["gold_gateway_server"] = types.SimpleNamespace(main=serve)
import desktop_light_worker
sys.argv = ["pgn-light-worker", "--serve-gold"]
raise SystemExit(desktop_light_worker.main())
"""


class GatewayCleanExit(unittest.TestCase):
    def run_gateway(self, code, *, stalled=False):
        driver = DRIVER.format(gold=P / "src/engine/gold", protocol=P / "src/protocol",
                               host=P / "src/engine/runtime_host", code=code, stalled=stalled)
        return subprocess.run([sys.executable, "-B", "-I", "-c", driver], capture_output=True, timeout=15)

    def test_stop_while_threads_log_ends_with_its_code(self):
        for code in (0, 3):
            for _ in range(5):
                result = self.run_gateway(code)
                self.assertEqual(code, result.returncode, result.stderr[-400:])
                self.assertFalse(b"Fatal Python error" in result.stderr, result.stderr[-400:])
                self.assertTrue(b"relay thread still logging" in result.stderr, result.stderr[-400:])
                self.assertIn(b"PGN_OWNED_WORK_READY_V1", result.stdout)

    def test_gateway_exits_even_with_a_daemon_holding_the_log_lock(self):
        for code in (0, 3):
            with self.subTest(code=code):
                result = self.run_gateway(code, stalled=True)
                self.assertEqual(code, result.returncode, result.stderr[-400:])
                self.assertFalse(b"Fatal Python error" in result.stderr, result.stderr[-400:])
                self.assertIn(b"PGN_OWNED_WORK_READY_V1", result.stdout)
                self.assertIn(b"gateway returned", result.stdout)
                self.assertFalse(b"slow log released before exit" in result.stderr, "Exit waited for the relay log")


if __name__ == "__main__":
    unittest.main()
