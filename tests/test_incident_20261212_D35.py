"""D35. Run the existing capture tests against the selected checkout, including the exporter child."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from incident_native import ROOT, build, qt_prefix


class Capture(unittest.TestCase):
    def test_exporter_final_bytes_truncated_data_and_retry(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            sources = [ROOT / "src/ui/diagnostic_capture_view.cpp", ROOT / "src/diagnostics/zip_archive.cpp"]
            if sys.platform == 'linux':
                libs = subprocess.check_output(['pkg-config', '--cflags', '--libs', 'Qt6Concurrent', 'zlib'],
                                               text=True).split()
            else:
                libs = ["-I" + str(qt_prefix() / "include/qt6/QtConcurrent"),
                        "-L" + str(qt_prefix() / "lib"), "-lQt6Concurrent", "-lz"]
            exe, env = build(ROOT / "tests/diagnostic_capture_retention_test.cpp", folder, sources + libs)
            env.update(HOME=tmp, USERPROFILE=tmp, APPDATA=tmp, LOCALAPPDATA=tmp, XDG_CONFIG_HOME=tmp)
            # The fast entry exercises the actual exporter and rejects damaged
            # and oversized entries. The unrelated 60 s GUI deadline is tested in CTest.
            result = subprocess.run([exe, "--quick"], cwd=folder, env=env, capture_output=True,
                                    text=True, errors="replace", timeout=60)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            for name in ("D05-cancel-refuse-retry", "D07-invalid-archive", "D07-exporter-limits"):
                self.assertIn("PASS " + name, result.stdout)
