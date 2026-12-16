"""AQT: isolate Qt's platform loader and require the deployed offscreen plugin."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from incident_native import qt_prefix
from incident_qt_package_probe import compile_probe


class QtPlatform(unittest.TestCase):
    def test_missing_platform_then_repaired_before_first_tab(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = Path(tmp)
            exe, toolkit = compile_probe(home)
            plugin_dir = home / "plugins" / "platforms"
            plugin_dir.mkdir(parents=True)
            (home / "qt.conf").write_text("[Paths]\nPlugins=plugins\n")
            env = {k: os.environ[k] for k in ("SystemRoot", "WINDIR") if k in os.environ}
            env.update({k: str(home) for k in ("HOME", "TEMP", "TMP", "APPDATA",
                                               "LOCALAPPDATA", "USERPROFILE", "XDG_RUNTIME_DIR")})
            env.update(PATH=toolkit["PATH"], QT_QPA_PLATFORM="offscreen", QT_LOGGING_TO_CONSOLE="1",
                       QT_QPA_PLATFORM_PLUGIN_PATH=str(plugin_dir), QT_PLUGIN_PATH=str(plugin_dir.parent))

            def run():
                return subprocess.run([exe], cwd=home, env=env, capture_output=True, timeout=15)

            first = run()
            self.assertEqual(first.returncode, 23, first.stderr[-700:])
            self.assertIn(b"offscreen", first.stderr)
            self.assertIn(b"platform plugin", first.stderr.lower())
            self.assertFalse(first.stdout)
            name = "qoffscreen.dll" if os.name == "nt" else "libqoffscreen.so"
            source = qt_prefix() / "share/qt6/plugins/platforms" / name
            if os.name != "nt" and not source.exists():
                source, = list((qt_prefix() / "lib").glob("*/qt6/plugins/platforms/" + name))
            installed = plugin_dir / name
            shutil.copyfile(source, installed)
            self.assertEqual(hashlib.sha256(installed.read_bytes()).digest(),
                             hashlib.sha256(source.read_bytes()).digest())
            retry = run()
            self.assertEqual(retry.returncode, 0, retry.stderr[-700:])
            record = json.loads(retry.stdout)
            self.assertEqual(record["platform"], "offscreen")
            self.assertEqual(record["index"], 0)
            self.assertFalse(record["visible"])
            if os.name == "nt":
                self.assertEqual(Path(record["loaded"]), installed.resolve())
