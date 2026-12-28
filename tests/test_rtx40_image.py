"""Dedicated GPU images share a host and are admitted independently.

Nothing is executed: the images are small inert files, and no GPU is used.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'src/engine/runtime_host'), str(ROOT / 'tools')]

import horizon_engine_capabilities as capabilities
import horizon_local_runtime as runtime
import pgn_native_contract as contract
from horizon_hardware_probe import compatible_architecture
from pgn_artifact_lease import program_file
from pgn_owned import image_hash
from pgn_plan import query_plan
from test_runtime_local_profile import Rpc
import stage_component_bundle as stage

PLATFORM = 'windows' if os.name == 'nt' else 'linux'
SUFFIX = '.exe' if os.name == 'nt' else ''
PUBLISHED = {
    ('windows', 86): 'F0B9F81B3F8B8316BEADAB8F04E90A85C412D6DABE2793548F05D66D1AF80DD5',
    ('windows', 120): '23D8396FCBABE2955CF947BE399FFD8B707D8734BCF3BB11F97F1FC356339CED',
    ('linux', 86): 'E0BC348BE993D53BDFED414A65125C8449492CB2A02C817483B24097D62DC55C',
    ('linux', 120): '80996328BEDBE84DD9DD25D5AB82EDE53897E83B21540F9A7B35378C37350859',
}
OLD, ADA, PROOF = b'published sm86 image', b'separate RTX 40 image', b'inert proof library'
TURING = b'separate Turing image'
RTX30 = dict(id='GPU-30303030-0000-0000-0000-000000000030', name='GeForce RTX 3090', compute_capability='8.6')
RTX40 = dict(id='GPU-40404040-0000-0000-0000-000000000040', name='GeForce RTX 4070', compute_capability='8.9')
RTX20 = dict(id='GPU-20202020-0000-0000-0000-000000000020', name='GeForce RTX 2060', compute_capability='7.5',
             memory_total_bytes=str(6 << 30), memory_used_bytes='0')


def sha(data):
    return hashlib.sha256(data).hexdigest().upper()


class Rtx40Image(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.bundle = Path(temporary.name).resolve()
        (self.bundle / 'bin').mkdir()
        proof = self.bundle / 'lib/proof' / PLATFORM
        proof.mkdir(parents=True)
        (proof / 'library').write_bytes(PROOF)
        manifest = json.dumps(dict(schema='SCOUT_EXACT_PROOF_RUNTIME_V1', libraries=[
            dict(file='library', bytes=len(PROOF), sha256=sha(PROOF))])).encode()
        (proof / 'manifest.json').write_bytes(manifest)
        for profile in (8, 16, 32, 64):
            image = self.image(86, profile)
            image.write_bytes(OLD)
            image.with_name(image.name + '.module.json').write_text(json.dumps(dict(
                schema=contract.MODULE_SCHEMA, resident_job_schema='SCOUT_RESIDENT_JOB_V1', image_sha256=sha(OLD),
                source_manifest_sha256=capabilities.NATIVE_SOURCE, gap_runtime_schema=contract.PROTOCOL,
                profile_k=profile, build_arch=86, exact_proof_manifest_sha256=sha(manifest))), encoding='utf-8')
        for profile in contract.ADA_PROFILES:
            self.image(89, profile).write_bytes(ADA)
        self.image(75, 64).write_bytes(TURING)
        for change in (patch.dict(capabilities.IMAGES, {(PLATFORM, 86): sha(OLD), (PLATFORM, 89): sha(ADA)}),
                       patch.dict(contract.ADA_IMAGES, {PLATFORM: sha(ADA)}),
                       patch.dict(contract.ADA_PROOF_MANIFESTS, {PLATFORM: sha(manifest)}),
                       patch.dict(contract.TURING_IMAGES, {PLATFORM: sha(TURING)}),
                       patch.dict(contract.TURING_PROOF_MANIFESTS, {PLATFORM: sha(manifest)}),
                       patch.object(contract, 'TURING_SOURCE_MANIFEST', sha(b'Turing source')),
                       patch.object(capabilities, 'TURING_SOURCE_MANIFEST', sha(b'Turing source'))):
            change.start()
            self.addCleanup(change.stop)

    def image(self, architecture, profile):
        return self.bundle / 'bin' / f'prime-gap-worker-sm{architecture}-k{profile}{SUFFIX}'

    def workers(self, capability):
        return capabilities.qualified_workers(self.bundle, compatible_architecture(capability))

    def test_published_images_keep_their_exact_identity(self):
        saved = capabilities.IMAGES.copy()
        saved[PLATFORM, 86] = PUBLISHED[PLATFORM, 86]  # replaced by setUp
        self.assertEqual({key: value for key, value in saved.items() if key in PUBLISHED}, PUBLISHED)

    def test_rtx30_uses_the_published_image_and_rtx40_its_own(self):
        self.assertEqual(self.workers('8.6'), [(k, self.image(86, k)) for k in (64, 32, 16, 8)])
        self.assertEqual(self.workers('8.9'), [(k, self.image(89, k)) for k in (64, 32)])

    def test_one_file_serves_every_profile_of_a_card_family(self):
        expected = {capability: self.workers(capability) for capability in ('8.6', '8.9')}
        metadata = {path: contract.module_metadata(path) for workers in expected.values() for _, path in workers}
        for path in metadata:
            if not path.stem.endswith('-k64'):
                path.unlink()
        for capability, workers in expected.items():
            self.assertEqual(self.workers(capability), workers)
        for path, value in metadata.items():
            self.assertEqual(contract.module_metadata(path), value)
            self.assertEqual(program_file(path), path.with_name(path.name.replace(path.stem[path.stem.rindex('-k'):], '-k64')))
            self.assertEqual(contract.file_sha(path), image_hash(path))
        self.assertEqual(program_file('nvidia-smi'), Path('nvidia-smi'))
        for profile in (8, 16, 32, 64):
            self.assertEqual(program_file(f'prime-gap-worker-opencl-k{profile}.exe'), Path('prime-gap-worker-opencl.exe'))
        self.image(86, 64).write_bytes(b'damaged')
        with self.assertRaises(ValueError):
            self.workers('8.6')
        self.image(86, 64).unlink()
        with self.assertRaises(FileNotFoundError):
            self.workers('8.6')

    def test_the_shared_file_is_started_under_the_name_of_its_profile(self):
        started = []
        def run(command, **options):
            started.append((command[0], options['executable']))
            raise subprocess.TimeoutExpired(command, 30)
        for architecture, profile in ((86, 32), (86, 8), (89, 32), (86, 64)):
            alias, shared = self.image(architecture, profile), self.image(architecture, 64)
            if alias != shared:
                alias.unlink()
            with patch('pgn_plan.subprocess.run', run), self.assertRaises(subprocess.TimeoutExpired):
                query_plan(alias, 1 << 66, 1000, {}, {})
            self.assertEqual(started.pop(), (str(alias), str(shared)))

    def test_rtx30_never_depends_on_the_rtx40_image(self):
        before = self.workers('8.6')
        for state in ('damaged', 'missing', 'unqualified'):
            with self.subTest(state=state):
                for profile in contract.ADA_PROFILES:
                    if state == 'damaged':
                        self.image(89, profile).write_bytes(b'damaged')
                    else:
                        self.image(89, profile).unlink(missing_ok=True)
                with patch.dict(contract.ADA_IMAGES, {PLATFORM: ''} if state == 'unqualified' else {}):
                    self.assertEqual(self.workers('8.6'), before)

    def test_rtx40_image_is_refused_with_a_clear_reason(self):
        with patch.dict(contract.ADA_IMAGES, {PLATFORM: ''}), \
             self.assertRaisesRegex(ValueError, 'no qualified engine for RTX 40'):
            self.workers('8.9')
        for profile in contract.ADA_PROFILES:
            image = self.image(89, profile)
            image.write_bytes(OLD)
            with self.assertRaisesRegex(ValueError, 'RTX 40 engine file is damaged.*' + image.name):
                self.workers('8.9')
            image.unlink()
            if profile == 64:  # the file of the others too
                with self.assertRaisesRegex(ValueError, 'RTX 40 engine file is missing.*' + image.name):
                    self.workers('8.9')
            image.write_bytes(ADA)
        self.workers('8.9')
        (self.bundle / 'lib/proof' / PLATFORM / 'library').write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'exact proof library is missing or changed'):
            self.workers('8.9')

    def test_a_metadata_file_cannot_change_the_rtx40_identity(self):
        image = self.image(89, 64)
        image.write_bytes(b'foreign image')
        image.with_name(image.name + '.module.json').write_text(json.dumps(dict(image_sha256=sha(b'foreign image'))))
        with self.assertRaisesRegex(ValueError, 'damaged'):
            contract.module_metadata(image)

    def test_rtx40_metadata_equals_the_published_one_but_for_its_image(self):
        old, new = (contract.module_metadata(self.image(a, 64)) for a in (86, 89))
        self.assertEqual(dict(old, image_sha256=sha(ADA)), new)

    def prepare(self, *devices):
        (self.bundle / 'network').mkdir(exist_ok=True)
        (self.bundle / 'network' / ('horizon-engine-host' + SUFFIX)).write_bytes(b'inert')
        (self.bundle / 'network/bootstrap.json').write_text(json.dumps(dict(
            schema='PGN_TESTNET_BOOTSTRAP_V1', genesis='1' * 64, checkpoint=dict(height=1, hash='2' * 64))))
        connection = dict(schema='PGN_CORE_LOCAL_CONNECTION_V1', genesis='1' * 64, rpc_port=48932,
                          wallet='test-wallet', cookie_file=str(self.bundle / '.cookie'))
        rows = [dict(row, implementation_architecture=compatible_architecture(row['compute_capability']))
                for row in devices]
        return runtime.prepare(self.bundle, self.bundle / 'state', connection,
                               dict(schema='PGN_LOCAL_HARDWARE_V1', devices=rows), rpc=Rpc())

    def test_both_cards_of_one_computer_get_their_own_engine(self):
        result = self.prepare(RTX40, RTX30)
        self.assertEqual(result['unsupported'], [])
        for profile, card, architecture in zip(result['profiles'], (RTX40, RTX30), ('89', '86'), strict=True):
            arguments = profile['network_arguments']
            self.assertEqual(profile['gpu_uuid'], card['id'])
            self.assertEqual(arguments[arguments.index('--architecture') + 1], architecture)

    def test_a_refused_rtx40_does_not_stop_the_rtx30_beside_it(self):
        for profile in contract.ADA_PROFILES:
            self.image(89, profile).unlink()
        result = self.prepare(RTX40, RTX30)
        self.assertEqual([row['gpu_uuid'] for row in result['profiles']], [RTX30['id']])
        (refused,) = result['unsupported']
        self.assertEqual(refused['id'], RTX40['id'])
        self.assertIn('RTX 40 engine file is missing', refused['reason'])

    def test_turing_and_rtx30_get_separate_authenticated_images(self):
        result = self.prepare(RTX20, RTX30)
        self.assertEqual(result['unsupported'], [])
        turing, ampere = result['profiles']
        self.assertEqual(turing['implementation_architecture'], 75)
        self.assertEqual(turing['max_profile_k'], 32)
        args = turing['network_arguments']
        self.assertEqual(args[args.index('--architecture') + 1], '75')
        self.assertEqual(ampere['implementation_architecture'], 86)
        self.assertNotIn('max_profile_k', ampere)
        metadata = contract.module_metadata(self.image(75, 32))
        self.assertEqual(metadata['build_arch'], 75)
        self.assertEqual(metadata['profile_k'], 32)
        self.assertEqual(metadata['image_sha256'], sha(TURING))

    def test_turing_never_accepts_an_ampere_identity(self):
        read = contract.module_metadata
        with patch.object(capabilities, 'module_metadata',
                          lambda path: read(Path(str(path).replace('-sm75-', '-sm86-')))):
            result = self.prepare(RTX20, RTX30)
        self.assertEqual([row['gpu_uuid'] for row in result['profiles']], [RTX30['id']])
        self.assertIn('Unqualified engine artifact', result['unsupported'][0]['reason'])

    def test_turing_profiles_reserve_display_space(self):
        for total, used, expected in ((4, 0, 16), (6, 0, 32), (8, 0, 32), (11, 0, 64),
                                      (4, 2, 8), (6, 2, 16)):
            with self.subTest(total=total, used=used):
                card = dict(RTX20, memory_total_bytes=str(total << 30), memory_used_bytes=str(used << 30))
                result = self.prepare(card)
                self.assertEqual(result['unsupported'], [])
                self.assertEqual(result['profiles'][0]['max_profile_k'], expected)
        for used, reason in ((str(3 << 30), 'Insufficient free GPU memory'),
                             (None, 'GPU memory could not be measured')):
            with self.subTest(used=used):
                card = dict(RTX20, memory_total_bytes=str(4 << 30), memory_used_bytes=used)
                result = self.prepare(card, RTX30)
                self.assertEqual([row['gpu_uuid'] for row in result['profiles']], [RTX30['id']])
                self.assertIn(reason, result['unsupported'][0]['reason'])

    def test_turing_refusal_is_per_card(self):
        image = self.image(75, 64)
        for contents, qualified, reason in ((None, True, 'missing'),
                                            (b'damaged', True, 'damaged'),
                                            (TURING, False, 'qualified engine')):
            with self.subTest(reason=reason):
                if contents is None:
                    image.unlink()
                else:
                    image.write_bytes(contents)
                with patch.dict(contract.TURING_IMAGES, {PLATFORM: sha(TURING) if qualified else ''}):
                    result = self.prepare(RTX20, RTX30)
                self.assertEqual([row['gpu_uuid'] for row in result['profiles']], [RTX30['id']])
                (refused,) = result['unsupported']
                self.assertEqual(refused['id'], RTX20['id'])
                self.assertIn(reason, refused['reason'])

    def test_turing_image_is_only_selected_for_exact_7_5(self):
        for capability in ('7.0', '6.1', '5.2'):
            with self.subTest(capability=capability):
                result = self.prepare(dict(RTX20, compute_capability=capability), RTX30)
                self.assertEqual([row['gpu_uuid'] for row in result['profiles']], [RTX30['id']])
                self.assertEqual(result['unsupported'][0]['id'], RTX20['id'])

    def test_a_damaged_rtx30_image_is_still_an_error(self):
        self.image(86, 64).write_bytes(b'damaged')
        with self.assertRaisesRegex(ValueError, 'Native image differs'):
            self.prepare(RTX30, RTX40)

    def test_installed_updaters_accept_the_images_and_would_refuse_a_metadata_file(self):
        for suffix in ('', '.exe'):
            for profile in contract.ADA_PROFILES:
                name = f'payload/gpu/EngineRuntime/bin/prime-gap-worker-sm89-k{profile}{suffix}'
                stage._code_path(name, 'gpu')
                with self.assertRaises(stage.StageError):
                    stage._code_path(name + '.module.json', 'gpu')


class Rtx40Pins(unittest.TestCase):
    def test_interface_and_engine_hold_the_same_image(self):
        text = (ROOT / 'src/mining/prime_gap_engine.cpp').read_text(encoding='utf-8')
        (pin,) = re.findall(r'constexpr auto AdaImage="([0-9A-F]*)";', text)
        self.assertEqual(pin, contract.ADA_IMAGES['windows'])
        for value in contract.ADA_IMAGES.values():
            self.assertRegex(value, r'\A(?:[0-9A-F]{64})?\Z')
            self.assertNotIn(value, PUBLISHED.values())

    def test_builder_makes_sm86_code_in_a_separate_file(self):
        if not (ROOT / 'src/engine/prime_gap_native/canonical-orders.bin').is_file():
            self.skipTest("The authenticated CUDA source requires canonical-orders.bin")
        with tempfile.TemporaryDirectory() as work:
            proof = Path(work) / 'proof'
            proof.mkdir()
            (proof / 'manifest.json').write_text('{"libraries":[]}')

            def dry_run(*targets):
                result = subprocess.run(
                    [sys.executable, '-I', '-B', '-X', 'utf8', str(ROOT / 'tools/build_native_cuda.py'),
                     '--output', str(Path(work) / 'out'), '--proof-runtime', str(proof), *targets, '--dry-run'],
                    capture_output=True, encoding='utf-8', timeout=30)
                self.assertEqual(result.returncode, 0, result.stderr)
                return json.loads(result.stdout)

            plan = dry_run('--architectures', '86', '89', '75')
            ampere_test, = dry_run('--turing-test-sm86')['outputs']
        published, rtx40, turing = plan['outputs']
        old, ada = published['command'], rtx40['command']
        self.assertEqual(Path(ada[-1]).name, 'prime-gap-worker-sm89-k64' + SUFFIX)
        self.assertEqual(old[:-1], ada[:-1])
        self.assertIn('-arch=sm_86', ada)
        self.assertRegex(turing['source_manifest_sha256'], r'\A[0-9A-F]{64}\Z')
        self.assertEqual(turing['source_manifest_sha256'], ampere_test['source_manifest_sha256'])
        command = turing['command']
        self.assertEqual(Path(command[-1]).name, 'prime-gap-worker-sm75-k64' + SUFFIX)
        self.assertIn('-gencode=arch=compute_75,code=sm_75', command)
        self.assertIn('-DPGN_RELEASE_BUILD_ARCH=75', command)
        self.assertNotIn('-dlto', command)
        test = ampere_test['command']
        self.assertTrue(ampere_test['test_only'])
        self.assertEqual(Path(test[-1]).name, 'prime-gap-worker-sm86-turing-test-k64' + SUFFIX)
        self.assertIn('-gencode=arch=compute_86,code=sm_86', test)
        self.assertIn('-DPGN_RELEASE_BUILD_ARCH=86', test)
        self.assertNotIn('-dlto', test)


if __name__ == '__main__':
    unittest.main()
