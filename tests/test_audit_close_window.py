"""F12. Use real Qt events with offline answers and the actual worker stop filter."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import TESTS, build


class AuditCloseWindow(unittest.TestCase):
    def test_wait_before_worker_stop(self):
        with tempfile.TemporaryDirectory() as work:
            exe, env = build(TESTS / "audit_close_window.cpp", Path(work))
            subprocess.run([exe], cwd=work, env=env, timeout=30, check=True)
