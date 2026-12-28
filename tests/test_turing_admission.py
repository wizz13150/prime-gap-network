"""Turing qualification and live profile ceiling with inert artifacts and hardware."""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src/engine/runtime_host"))

import horizon_engine_capabilities as capabilities
import horizon_hardware_probe as hardware
import horizon_scientific_bundle as scientific
import pgn_native_contract as contract


TURING = "GPU-75000000-0000-0000-0000-000000000075"
AMPERE = "GPU-86000000-0000-0000-0000-000000000086"
PLATFORM = "windows" if os.name == "nt" else "linux"
SUFFIX = ".exe" if os.name == "nt" else ""


def row(identity, gpu, cc, memory, used):
    return f"{identity},{gpu},{cc},580,{memory},{used},0,N/A,N/A,40,1500,5001\n"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest().upper()


class TuringAdmissionTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(dir=ROOT / "qualification/turing")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        (self.root / "bin").mkdir()
        self.image = self.root / "bin" / f"prime-gap-worker-sm75-k64{SUFFIX}"
        self.image.write_bytes(b"inert Turing fixture")
        path = self.root / "lib/proof" / PLATFORM
        path.mkdir(parents=True)
        proof = path / "proof-fixture"
        proof.write_bytes(b"inert proof fixture")
        self.manifest = path / "manifest.json"
        self.manifest.write_text(json.dumps({
            "schema": "SCOUT_EXACT_PROOF_RUNTIME_V1",
            "libraries": [{"file": proof.name, "bytes": proof.stat().st_size, "sha256": digest(proof)}],
        }), encoding="utf-8")

    def qualification(self, *, proof=True):
        image = patch.dict(contract.TURING_IMAGES, {PLATFORM: digest(self.image)})
        manifest = patch.dict(contract.TURING_PROOF_MANIFESTS,
                              {PLATFORM: digest(self.manifest) if proof else ""})
        self.addCleanup(image.stop)
        self.addCleanup(manifest.stop)
        image.start()
        manifest.start()

    def inventory(self, *, used=0, cc="7.5"):
        stdout = row(TURING, "GTX 1650", cc, 4096, used) + row(AMPERE, "RTX 3070", "8.6", 8192, 0)
        return patch.object(hardware, "query", return_value=SimpleNamespace(returncode=0, stdout=stdout))

    def test_exact_turing_capability_when_requested(self):
        available = (75, 86, 89, 120)
        for cc, architecture in (("7.0", None), ("7.5", 75), ("7.6", None), ("8.6", 86),
                                 ("8.9", 89), ("12.0", 120), ("12.1", 120)):
            with self.subTest(cc=cc):
                self.assertEqual(hardware.compatible_architecture(cc, available), architecture)

    def test_unqualified_turing_never_affects_ampere(self):
        self.qualification(proof=False)
        with self.inventory():
            turing, ampere = hardware.probe(program="fixture", bundle=self.root)["devices"]
        self.assertIsNone(turing["implementation_architecture"])
        self.assertFalse(turing["engine_qualified"])
        self.assertNotIn("max_profile_k", turing)
        self.assertRegex(turing["engine_refusal_reason"], "no qualified engine")
        self.assertEqual(ampere["implementation_architecture"], 86)
        self.assertNotIn("engine_qualified", ampere)
        self.assertNotIn("max_profile_k", ampere)

    def test_only_authenticated_profiles_up_to_memory_ceiling_are_offered(self):
        self.qualification()
        with self.inventory():
            turing = hardware.probe(program="fixture", bundle=self.root)["devices"][0]
        self.assertEqual(turing["implementation_architecture"], 75)
        self.assertIs(turing["engine_qualified"], True)
        self.assertEqual(turing["max_profile_k"], 16)
        workers = scientific.qualified_bundle_workers(self.root, 75, max_profile_k=turing["max_profile_k"])
        self.assertEqual([profile for profile, _ in workers], [16, 8])
        self.assertEqual(workers[0][1].name, f"prime-gap-worker-sm75-k16{SUFFIX}")
        with self.assertRaisesRegex(ValueError, "ceiling"):
            capabilities.qualified_workers(self.root, 75, max_profile_k=1)
        self.image.write_bytes(b"changed")
        with self.inventory():
            turing, ampere = hardware.probe(program="fixture", bundle=self.root)["devices"]
        self.assertFalse(turing["engine_qualified"])
        self.assertEqual(ampere["implementation_architecture"], 86)

    def test_live_launch_rechecks_uuid_exact_capability_and_memory(self):
        self.qualification()
        with patch.object(hardware.shutil, "which", return_value="fixture"), self.inventory(used=2048):
            self.assertEqual(hardware.turing_profile_for_gpu(self.root, TURING.lower()), 8)
            with self.assertRaisesRegex(ValueError, "requires CUDA compute capability 7.5"):
                hardware.turing_profile_for_gpu(self.root, AMPERE)
            with self.assertRaisesRegex(ValueError, "unavailable"):
                hardware.turing_profile_for_gpu(self.root, "GPU-missing")
        with patch.object(hardware.shutil, "which", return_value="fixture"), self.inventory(used=4096):
            with self.assertRaisesRegex(ValueError, "Insufficient free GPU memory"):
                hardware.turing_profile_for_gpu(self.root, TURING)

    def test_qualified_turing_keeps_its_ordinary_profiles_with_a_scientific_descriptor(self):
        self.qualification()
        descriptor = self.root / scientific.DESCRIPTOR
        descriptor.parent.mkdir()
        descriptor.write_text(json.dumps({
            "schema": "PGN_SCOPED_SCIENTIFIC_SOURCE_V1",
            "architecture": 86,
            "worker": {"path": "bin/prime-gap-worker-sm86-k64.exe", "sha256": "A" * 64},
            "table": {},
            "producer": {},
            "domain_end_exclusive": "1000000000000000000000",
            "preparation": {},
        }), encoding="utf-8")
        workers = scientific.qualified_bundle_workers(self.root, 75, max_profile_k=16)
        self.assertEqual([profile for profile, _ in workers], [16, 8])
        self.assertTrue(all(path.name.startswith("prime-gap-worker-sm75-") for _, path in workers))
        with self.assertRaises(scientific.UnsupportedScientificArchitecture):
            scientific.qualified_bundle_workers(self.root, 120)


if __name__ == "__main__":
    unittest.main()
