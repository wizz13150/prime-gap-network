"""Exercise D31 through the Qt dialog using the actual installer refusal."""
import json
from pathlib import Path
import subprocess
import tempfile
from types import SimpleNamespace
import unittest

from incident_native import build, ROOT, TESTS
from incident_updates_common import install, stage


class ExplicitRepair(unittest.TestCase):
    def test_select_same_version_core_only_after_signed_dependency_mismatch(self):
        image = b"inert"
        row = dict(path="core.exe", bytes=len(image), sha256=stage.sha(image))
        core = dict(id="core", version="1.0", abi="qa.1")
        old = dict(components=[dict(core, files=[row])])
        signed = dict(row, path="payload/core/Core/core.exe", sha256=stage.sha(b"other"))
        gpu = dict(id="gpu", version="1.1", dependencies=[core], files=[])
        release = dict(release_version="1.1", network="testnet",
                       components=[dict(core, files=[signed], dependencies=[]), gpu])
        with self.assertRaises(stage.StageError) as refusal:
            install.CohortStore._merged_preparation(
                SimpleNamespace(context={"platform": "windows-x86_64"}), old, release, {"gpu"})
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            components = []
            for name in ("ui", "core", "gpu", "cpu"):
                program = folder / (name + ".exe")
                program.write_bytes(image)
                program.chmod(0o700)
                components.append(dict(id=name, version="1.0", files=[dict(row, path=program.name)]))
            manifest = dict(schema="PGN_COMPONENT_MANIFEST_V1", published=True,
                            network="testnet", release_version="1.0", components=components)
            (folder / "components.json").write_text(json.dumps(manifest), encoding="utf-8")
            exe, env = build(TESTS / "update_core_repair_dialog.cpp", folder, [
                ROOT / "src/ui/component_versions_dialog.cpp",
                ROOT / "src/update/component_update_service.cpp", "-lQt6Concurrent"])
            env.update(PGN_HORIZON_HOME=work, PGN_TEST_CORE_REFUSAL=str(refusal.exception))
            env.pop("PGN_TEST_DIALOG_HELPER", None)
            subprocess.run([exe], cwd=folder, env=env, timeout=40, check=True)


if __name__ == "__main__":
    unittest.main()
