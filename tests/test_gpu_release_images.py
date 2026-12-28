"""Exercise GPU release pin generation and staging with inert platform images."""

from contextlib import redirect_stdout
from hashlib import sha256
from io import StringIO
import json
from pathlib import Path
import runpy
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))

import gpu_release_images as release
import pin_gpu_release_images as pin


def image_bytes(platform, label):
    header = bytearray(80)
    if platform == 'windows':
        header[:2] = b'MZ'
        header[60:64] = (64).to_bytes(4, 'little')
        header[64:70] = b'PE\0\0\x64\x86'
    else:
        header[:6] = b'\x7fELF\x02\x01'
        header[18:20] = b'\x3e\x00'
    return bytes(header) + label.encode('ascii')


class GpuReleaseImagesTests(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory(dir=ROOT / 'tests')))
        self.enterContext(patch.dict(release.OPENCL_IMAGES, {'windows': {}, 'linux': {}}))
        self.enterContext(patch.dict(release.TURING_IMAGES, {'windows': '', 'linux': ''}))
        self.enterContext(patch.dict(release.TURING_PROOF_MANIFESTS, {'windows': '', 'linux': ''}))

    def fixture(self, platform):
        root = self.root / platform
        artifacts = root / 'artifacts'
        artifacts.mkdir(parents=True)
        runtime = root / 'EngineRuntime'
        proof = runtime / 'lib/proof' / platform
        proof.mkdir(parents=True)
        library = b'inert proof runtime'
        (proof / 'proof-library').write_bytes(library)
        (proof / 'manifest.json').write_text(json.dumps({
            'schema': 'SCOUT_EXACT_PROOF_RUNTIME_V1',
            'libraries': [{'file': 'proof-library', 'bytes': len(library), 'sha256': sha256(library).hexdigest()}],
        }), encoding='utf-8')
        opencl = artifacts / release.image_name(platform, 'opencl')
        turing = artifacts / release.image_name(platform, 'sm75-k64')
        opencl.write_bytes(image_bytes(platform, 'OpenCL'))
        turing.write_bytes(image_bytes(platform, 'Turing'))
        source = artifacts / 'OPENCL-SOURCE.json'
        source.write_bytes(b'{"fixture": true}\n')
        return runtime, proof, artifacts, opencl, turing, source

    def publish(self, platforms):
        output = self.root / 'pins.py'
        arguments = ['--output', str(output)]
        for platform, (_, proof, _, opencl, turing, source) in platforms.items():
            for flag, value in (('opencl-worker', opencl), ('opencl-source-manifest', source),
                                ('turing-worker', turing), ('proof-runtime', proof)):
                arguments += [f'--{platform}-{flag}', str(value)]
        with redirect_stdout(StringIO()):
            pin.main(arguments)
        return runpy.run_path(str(output))

    def load_pins(self, published):
        for key in ('OPENCL_IMAGES', 'TURING_IMAGES', 'TURING_PROOF_MANIFESTS'):
            self.enterContext(patch.dict(getattr(release, key), published[key]))

    def test_one_invocation_pins_and_stages_both_platforms(self):
        pristine = pin.OUTPUT.read_bytes()
        platforms = {platform: self.fixture(platform) for platform in release.PLATFORMS}
        self.load_pins(self.publish(platforms))
        self.assertEqual(pin.OUTPUT.read_bytes(), pristine)
        for platform, (runtime, proof, artifacts, opencl, turing, source) in platforms.items():
            with self.subTest(platform=platform):
                manifest = (proof / 'manifest.json').read_bytes()
                opencl_digest = sha256(opencl.read_bytes()).hexdigest()
                turing_digest = sha256(turing.read_bytes()).hexdigest()
                self.assertEqual(release.OPENCL_IMAGES[platform], {
                    opencl_digest.upper(): sha256(source.read_bytes()).hexdigest().upper(),
                })
                files = release.stage_gpu_release_images(runtime, platform, artifacts)
                self.assertEqual(len(files), 9)
                self.assertEqual(set(files), {
                    'bin/' + release.image_name(platform, family)
                    for family in ['opencl', *(f'{group}-k{k}' for group in ('opencl', 'sm75') for k in (8, 16, 32, 64))]
                })
                self.assertEqual({name: sha256((runtime / name).read_bytes()).hexdigest() for name in files}, files)
                self.assertEqual([*files.values()].count(opencl_digest), 5)
                self.assertEqual([*files.values()].count(turing_digest), 4)
                self.assertEqual(release.stage_gpu_release_images(runtime, platform, artifacts), files)
                self.assertEqual(release.stage_gpu_release_images(runtime, platform), files)
                self.assertEqual((proof / 'manifest.json').read_bytes(), manifest)
                self.assertEqual((proof / 'proof-library').read_bytes(), b'inert proof runtime')

    def test_changed_proof_and_cross_platform_images_cannot_be_staged(self):
        runtime, proof, artifacts, opencl, _, _ = fixture = self.fixture('linux')
        self.load_pins(self.publish({'linux': fixture}))
        (proof / 'proof-library').write_bytes(b'changed proof bytes')
        with self.assertRaisesRegex(ValueError, 'proof library'):
            release.stage_gpu_release_images(runtime, 'linux', artifacts)
        self.assertFalse((runtime / 'bin').exists())
        (proof / 'proof-library').write_bytes(b'inert proof runtime')
        opencl.write_bytes(image_bytes('windows', 'OpenCL'))
        with self.assertRaisesRegex(ValueError, 'Linux x86_64'):
            release.stage_gpu_release_images(runtime, 'linux', artifacts)
        self.assertFalse((runtime / 'bin').exists())

    def test_platforms_can_publish_one_family_at_a_time(self):
        win_runtime, _, win_artifacts, opencl, _, source = self.fixture('windows')
        linux_runtime, proof, linux_artifacts, _, turing, _ = self.fixture('linux')
        output = self.root / 'independent-pins.py'
        with redirect_stdout(StringIO()):
            pin.main(['--output', str(output), '--windows-opencl-worker', str(opencl),
                      '--windows-opencl-source-manifest', str(source),
                      '--linux-turing-worker', str(turing), '--linux-proof-runtime', str(proof)])
        self.load_pins(runpy.run_path(str(output)))
        windows_files = release.stage_gpu_release_images(win_runtime, 'windows', win_artifacts)
        linux_files = release.stage_gpu_release_images(linux_runtime, 'linux', linux_artifacts)
        self.assertEqual(len(windows_files), 5)
        self.assertEqual(len(linux_files), 4)
        self.assertTrue(all('opencl' in path for path in windows_files))
        self.assertTrue(all('sm75' in path for path in linux_files))

    def test_empty_pins_leave_legacy_runtime_unchanged_and_reject_unpinned_extras(self):
        runtime = self.root / 'EngineRuntime'
        binaries = runtime / 'bin'
        binaries.mkdir(parents=True)
        legacy = binaries / 'prime-gap-worker-sm86-k64.exe'
        legacy.write_bytes(b'legacy')
        self.assertEqual(release.stage_gpu_release_images(runtime, 'windows'), {})
        self.assertEqual(list(binaries.iterdir()), [legacy])
        worker = binaries / 'prime-gap-worker-opencl.exe'
        worker.write_bytes(image_bytes('windows', 'OpenCL'))
        with self.assertRaisesRegex(ValueError, 'Unexpected GPU release image'):
            release.qualified_gpu_files(runtime, 'windows')

    def test_no_alias_may_be_missing_or_have_different_bytes(self):
        runtime, _, artifacts, _, _, _ = fixture = self.fixture('windows')
        self.load_pins(self.publish({'windows': fixture}))
        release.stage_gpu_release_images(runtime, 'windows', artifacts)
        alias = runtime / 'bin' / 'prime-gap-worker-sm75-k16.exe'
        alias.unlink()
        with self.assertRaisesRegex(ValueError, 'Missing or oversized'):
            release.qualified_gpu_files(runtime, 'windows')
        alias.write_bytes(image_bytes('windows', 'another Turing image'))
        with self.assertRaisesRegex(ValueError, 'Unqualified GPU release image'):
            release.stage_gpu_release_images(runtime, 'windows', artifacts)


if __name__ == '__main__':
    unittest.main()
