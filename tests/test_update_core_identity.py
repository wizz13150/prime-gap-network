"""Version equality does not prove that the loaded Core is the signed dependency."""
from pathlib import Path
import json
import zipfile
import sys
import unittest
from types import SimpleNamespace
ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "src/update")]
import horizon_component_install as install
import stage_component_bundle as stage
import test_running_update_base as running


class CoreIdentityTests(unittest.TestCase):
    def test_incompatible_dependency_cannot_change_a_portable_selector(self):
        # Reuse the real portable installation, staging and selection path.
        # The fixture supplies the authenticated receipt, as in RunningBaseTests.
        f = running.RunningBaseTests()
        f.setUp()
        self.addCleanup(f.tearDown)
        version = next(c for c in f.context["installed"] if c["id"] == "core")
        cpu = f.manifest["components"][0]
        cpu["dependencies"] = [dict(version)]
        path = "payload/core/" + running.PRIMARY["core"]
        local = (f.fresh / running.PRIMARY["core"]).read_bytes()
        other = local[:-1] + bytes([local[-1] ^ 1])
        f.manifest["components"].append(dict(
            version, primary=path, dependencies=[],
            files=[dict(path=path, bytes=len(other), sha256=stage.sha(other))]))
        archive = f.root / "update.zip"
        with zipfile.ZipFile(archive) as source:
            image = source.read(cpu["primary"])
        with zipfile.ZipFile(archive, "w") as bundle:
            bundle.writestr("component-bundle.json", json.dumps(f.manifest))
            bundle.writestr(cpu["primary"], image)
            bundle.writestr(path, other)
        cache = stage.init_cache(f.root / "stage-core", f.context)
        folder, plan = stage.stage_bundle(archive, stage.sha(archive.read_bytes()),
                                          f.context, f.context_sha, cache, ["cpu"])
        self.assertEqual(plan["selected_with_dependencies"], ["cpu"])
        f.receipt.update(stage=str(folder), manifest_sha256=plan["manifest_sha256"])
        before = f.store.current()
        with self.assertRaisesRegex(stage.StageError, "Core.*signed"):
            f.prepare(self.fail)
        self.assertEqual(f.store.current(), before)
        self.assertFalse((f.store.root / "cohorts").exists())

    def test_equal_core_version_requires_the_signed_files_before_reuse(self):
        for platform, extension in (("windows-x86_64", ".exe"), ("linux-x86_64", "")):
            context = SimpleNamespace(context={"platform":platform})
            core = dict(id="core", version="1.0.23", abi="catalogue")
            engine = dict(id="gpu", version="1.0.59", dependencies=[dict(core)], files=[])
            files = [dict(path="pgn-core"+extension, bytes=2, sha256="1"*64),
                     dict(path="core-template.json", bytes=3, sha256="2"*64)]
            signed = [dict(row, path="payload/core/Core/"+row["path"]) for row in files]
            new = dict(release_version="1.0", network="testnet",
                       components=[dict(core, files=signed, dependencies=[]), engine])
            def merge(installed, selected):
                old = dict(components=[dict(id="core", version="1.0.23", files=installed)])
                return install.CohortStore._merged_preparation(context, old, new, selected)[0]
            self.assertEqual(len(merge(files[::-1], {"gpu"})["components"]), 2)
            for stale in ([dict(files[0], sha256="3"*64), files[1]], files[:1],
                          [files[0], dict(files[1], bytes=50)]):
                with self.assertRaisesRegex(stage.StageError, "Core.*signed"):
                    merge(stale, {"gpu"})
                replaced = merge(stale, {"gpu", "core"})
                self.assertEqual(replaced["components"][0]["files"], files)


if __name__ == "__main__":
    unittest.main()
