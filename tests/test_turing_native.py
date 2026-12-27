"""CPU-only checks of staged sm75 admission and the desktop card picker."""

import json
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile
import unittest

import incident_gpu_compatibility as compatibility
import incident_native as native


def device_logic(path):
    source = path.read_text(encoding="utf-8")
    start = source.index("static std::string jsonString(const char *text)")
    return source[start:source.index("struct PgnHostTables", start)]


class TuringAdmissionTests(unittest.TestCase):
    def test_exact_native_and_per_card_desktop_admission(self):
        overlay_path = native.ROOT / "qualification/turing/native_source.py"
        with tempfile.TemporaryDirectory(prefix="sol33-admission-") as directory:
            folder = Path(directory)
            for name in ("search_worker.cu", "segmented_sieve.cuh", "search_pipeline.cuh"):
                shutil.copyfile(compatibility.CUDA / name, folder / name)
            overlay = runpy.run_path(str(overlay_path))
            overlay["apply_turing_source"](folder)

            code = compatibility.fixture_code()
            original = device_logic(compatibility.CUDA / "search_worker.cu")
            staged = device_logic(folder / "search_worker.cu")
            self.assertEqual(code.count(original), 1)
            fixture = folder / "turing_admission.cpp"
            fixture.write_text("#define PGN_TEST_TURING\n" + overlay["GEOMETRY"] + code.replace(original, staged),
                               encoding="utf-8")

            devices = compatibility.inventory()
            turing = dict(devices["turing"], implementation_architecture=75, shared=65536)
            ampere = devices["ampere"]
            qualified = dict(turing, engine_qualified=True)
            native_cases = dict(devices, turing=turing, unmapped=dict(turing, mapped=False),
                                few_threads=dict(turing, threads=511), low_shared=dict(turing, shared=65535))
            light = {
                "mixed_unqualified": {"devices": [turing, ampere]},
                "qualified": {"devices": [qualified]},
                "wrong_cc": {"devices": [dict(qualified, compute_capability="7.0"), ampere]},
            }
            (folder / "facts.json").write_text(json.dumps(dict(native=native_cases, light=light, images=[""])),
                                               encoding="utf-8")

            exe, env = native.build(fixture, folder)
            outcome = subprocess.run([exe], cwd=folder, env=env, capture_output=True, timeout=20, check=True)
            *reports, result = map(json.loads, outcome.stdout.splitlines())
            self.assertEqual({name for name, row in result["admission"].items() if row["sm75"]}, {"turing"})
            self.assertEqual(
                {name for name, report in zip(result["order"], reports, strict=True)
                 if report["devices"][0]["supported_cc"]},
                {"turing", "unmapped", "few_threads", "low_shared"},
            )
            for capability in (b"7.0", b"6.1", b"8.6"):
                self.assertIn(b"requires CUDA compute capability 7.5; found " + capability, outcome.stderr)
            for name in ("mixed_unqualified", "wrong_cc"):
                self.assertEqual(result["light"][name], dict(gpu=ampere["id"], arch="86", buttons=[ampere["id"]]))
            self.assertEqual(result["light"]["qualified"], dict(gpu=turing["id"], arch="75", buttons=[turing["id"]]))
            self.assertEqual(result["pins"][""], 0)


if __name__ == "__main__":
    unittest.main()
