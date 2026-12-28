from pathlib import Path
import copy
import hashlib
import importlib.util
import json
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'tests')]
from test_component_staging import pe

spec = importlib.util.spec_from_file_location('component_manifest', ROOT / 'tools/generate_component_manifest.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class ComponentManifestTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name)
        (self.root / 'program.bin').write_bytes(b'inert code fixture')
        self.spec = dict(release_version='0.1.0-dev', network='testnet', published=False,
                         components=[dict(id='ui', version='0.1.0-dev', root=str(self.root),
                                          files=['program.bin'])])

    def tearDown(self):
        self.temporary.cleanup()

    def test_declared_version_bound_to_exact_artifact_without_exporting_local_root(self):
        result = module.build(self.spec)
        self.assertNotIn(str(self.root), json.dumps(result))
        self.assertEqual(result['components'][0]['version'], '0.1.0-dev')
        self.assertEqual(result['components'][0]['files'][0]['sha256'], hashlib.sha256(b'inert code fixture').hexdigest())
        self.assertFalse(result['published'])

    def test_missing_version_is_not_guessed_from_program_name(self):
        del self.spec['components'][0]['version']
        with self.assertRaises(ValueError):
            module.build(self.spec)

    def test_mutable_wallet_or_credential_files_are_not_components(self):
        for path in ('wallet.dat', 'wallets/default', '.cookie', 'history.sqlite', 'secret.key'):
            self.spec['components'][0]['files'] = [path]
            with self.assertRaises(ValueError):
                module.build(self.spec)

    def test_path_traversal_or_ads_is_rejected(self):
        for path in ('../secret', '/absolute', 'C:/absolute', 'file:stream', 'dir\\file', 'a//b'):
            self.spec['components'][0]['files'] = [path]
            with self.assertRaises(ValueError):
                module.build(self.spec)

    def test_duplicate_component_or_case_aliased_path_is_rejected(self):
        self.spec['components'].append(copy.deepcopy(self.spec['components'][0]))
        with self.assertRaises(ValueError):
            module.build(self.spec)
        self.spec['components'].pop()
        self.spec['components'][0]['files'] = ['program.bin', 'PROGRAM.BIN']
        with self.assertRaises(ValueError):
            module.build(self.spec)

    def test_no_system_root_or_unknown_component(self):
        self.spec['components'][0]['root'] = self.root.anchor
        with self.assertRaises(ValueError):
            module.build(self.spec)
        self.spec['components'][0]['root'] = str(self.root)
        self.spec['components'][0]['id'] = 'wallet'
        with self.assertRaises(ValueError):
            module.build(self.spec)

    def test_windows_optional_gpu_images_reach_the_update_stage_with_exact_hashes(self):
        import build_component_bundle as builder
        import gpu_release_images as images
        import stage_component_bundle as stage

        cohort = self.root / 'cohort'
        runtime = cohort / 'EngineRuntime'
        source = self.root / 'qualified-images'
        source.mkdir()
        opencl, turing = pe() + b'OpenCL fixture', pe() + b'Turing fixture'
        (source / 'prime-gap-worker-opencl.exe').write_bytes(opencl)
        (source / 'prime-gap-worker-sm75-k64.exe').write_bytes(turing)
        proof = pe() + b'Proof library fixture'
        proof_manifest = json.dumps(dict(schema='SCOUT_EXACT_PROOF_RUNTIME_V1', libraries=[dict(
            file='libflint.dll', bytes=len(proof), sha256=hashlib.sha256(proof).hexdigest().upper(),
        )])).encode()
        genesis = '5' * 64
        existing = {
            'network/horizon-engine-host.exe': pe(),
            'network/bootstrap.json': json.dumps(dict(schema='PGN_TESTNET_BOOTSTRAP_V1', genesis=genesis,
                                                      checkpoint=dict(height=1, hash='6' * 64))).encode(),
            'bin/prime-gap-worker-sm86-k64.exe': pe() + b'Existing RTX fixture',
            'lib/proof/windows/manifest.json': proof_manifest,
            'lib/proof/windows/libflint.dll': proof,
        }
        for name, data in existing.items():
            path = runtime / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        declaration = dict(release_version='2.0', network='testnet', published=False, platform='windows-x86_64',
                           components=[dict(id='gpu', version='2.0', root=str(runtime), files=list(existing))])
        expected = {**existing, 'bin/prime-gap-worker-opencl.exe': opencl}
        for profile in (8, 16, 32, 64):
            expected[f'bin/prime-gap-worker-opencl-k{profile}.exe'] = opencl
            expected[f'bin/prime-gap-worker-sm75-k{profile}.exe'] = turing

        context_path = self.root / 'context.json'
        context_path.write_text(json.dumps(dict(
            schema='PGN_COMPONENT_STAGE_CONTEXT_V1', network='testnet', genesis_hash=genesis,
            platform='windows-x86_64', compatibility_set='qa.cohort', minimum_sequence=1,
            installed=[], protected_roots=[str(cohort)],
        )), encoding='utf-8')
        with patch.dict(images.OPENCL_IMAGES['windows'], {hashlib.sha256(opencl).hexdigest().upper(): 'A' * 64}), \
             patch.dict(images.TURING_IMAGES, windows=hashlib.sha256(turing).hexdigest().upper()), \
             patch.dict(images.TURING_PROOF_MANIFESTS, windows=hashlib.sha256(proof_manifest).hexdigest().upper()):
            manifest = module.build(declaration, gpu_images=source)
            (cohort / 'components.json').write_text(json.dumps(manifest), encoding='utf-8')
            archive = self.root / 'components.zip'
            receipt = builder.build(cohort, context_path, archive, 2, '2.0', 'qa.1')
        self.assertEqual({row['path']: (row['bytes'], row['sha256']) for row in manifest['components'][0]['files']},
                         {name: (len(data), hashlib.sha256(data).hexdigest()) for name, data in expected.items()})

        cache = self.root / 'stage'
        context, context_hash = stage.read_context(context_path)
        stage.init_cache(cache, context)
        staged, _ = stage.stage_bundle(archive, receipt['archive_sha256'], context, context_hash, cache, ['gpu'],
                                       verified_catalog=receipt['manifest'])
        for name, data in expected.items():
            self.assertEqual((staged / 'payload/gpu/EngineRuntime' / name).read_bytes(), data, name)


if __name__ == '__main__':
    unittest.main()
