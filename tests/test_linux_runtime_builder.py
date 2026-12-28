"""Check source-build inventory against the assembled files, without running them."""
from pathlib import Path
import hashlib
import importlib.util
import io
import json
import struct
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
spec=importlib.util.spec_from_file_location('linux_runtime_builder',ROOT/'tools/build_linux_runtime.py')
builder=importlib.util.module_from_spec(spec)
spec.loader.exec_module(builder)


class LinuxRuntimeBuilderTests(unittest.TestCase):
    def test_source_declaration_drives_every_inventory_row(self):
        with tempfile.TemporaryDirectory()as folder:
            root=Path(folder)
            versions=dict(ui='2099.1.1.7',core='2099.1.1.3',gpu='2099.1.1.9',cpu='2099.1.1.2')
            declaration=root/'versions.json'
            declaration.write_text(json.dumps(versions),encoding='utf-8')
            versions=builder.load_versions(declaration)
            files={'PGN-Horizon':b'new UI','Core/pgn-core':b'new Core',
                   'EngineRuntime/network/horizon-engine-host':b'new host',
                   'EngineRuntime/cpu/horizon-cpu-controller':b'new CPU'}
            runtime=root/'runtime'
            for name,data in files.items():
                path=runtime/name
                path.parent.mkdir(parents=True,exist_ok=True)
                path.write_bytes(data)
            (runtime/'components.json').write_text('{"old":"inventory"}',encoding='utf-8')
            # The published GPU images are the subject of the last test: this one only follows the versions.
            with patch('gpu_release_images.qualified_gpu_files',return_value={}):
                manifest=builder.write_inventory(runtime,versions)
            self.assertEqual(json.loads((runtime/'components.json').read_text()),manifest)
            self.assertEqual(manifest['release_version'],versions['ui'])
            self.assertEqual({x['id']:x['version']for x in manifest['components']},versions)
            prefixes=dict(ui='',core='Core/',gpu='EngineRuntime/',cpu='EngineRuntime/cpu/')
            observed={prefixes[c['id']]+f['path']:f for c in manifest['components']for f in c['files']}
            self.assertEqual(set(observed),set(files))
            for name,data in files.items():
                self.assertEqual(observed[name]['bytes'],len(data))
                self.assertEqual(observed[name]['sha256'],hashlib.sha256(data).hexdigest())

    def test_incomplete_or_invalid_declaration_cannot_label_a_build(self):
        with tempfile.TemporaryDirectory()as folder:
            path=Path(folder)/'versions.json'
            for change in ({'gpu':None},{'ui':'bad version'},{'core':''},{'extra':'1'}):
                versions=dict(builder.VERSIONS)
                versions.update(change)
                path.write_text(json.dumps(versions),encoding='utf-8')
                with self.subTest(change=change),self.assertRaises(ValueError):builder.load_versions(path)
            versions.pop('cpu')
            path.write_text(json.dumps(versions),encoding='utf-8')
            with self.assertRaises(ValueError):builder.load_versions(path)

    def test_native_inputs_stage_both_gpu_families_in_the_ubuntu_inventory(self):
        from gpu_release_images import OPENCL_IMAGES, TURING_IMAGES, TURING_PROOF_MANIFESTS
        from stage_component_bundle import gpu_worker_files
        with tempfile.TemporaryDirectory() as folder, patch.object(sys, 'path', sys.path.copy()):
            work = Path(folder)
            archive = work / 'qualified-native-inputs.tar.gz'
            data = b'legacy CUDA fixture'
            library = b'existing proof library'
            proof = json.dumps(dict(schema='SCOUT_EXACT_PROOF_RUNTIME_V1', libraries=[dict(
                file='libproof.so', bytes=len(library), sha256=hashlib.sha256(library).hexdigest())])).encode()
            with tarfile.open(archive, 'w:gz') as package:
                for name, contents in {'bin/prime-gap-worker-sm86-k64': data,
                                       'lib/proof/linux/libproof.so': library,
                                       'lib/proof/linux/manifest.json': proof}.items():
                    item = tarfile.TarInfo('PGN-Horizon/EngineRuntime/' + name)
                    item.size = len(contents)
                    package.addfile(item, io.BytesIO(contents))
            images = work / 'images'
            images.mkdir()
            workers = gpu_worker_files('linux-x86_64')
            image = bytearray(128)
            image[:7] = b'\x7fELF\x02\x01\x01'
            struct.pack_into('<HHI', image, 16, 3, 62, 1)
            opencl, turing = image + b'OpenCL', image + b'Turing'
            for family, contents in {'opencl': opencl, 'turing': turing}.items():
                (images / Path(workers[family]).name).write_bytes(contents)
            opencl_hash, turing_hash = (hashlib.sha256(contents).hexdigest() for contents in (opencl, turing))
            proof_hash = hashlib.sha256(proof).hexdigest()
            sys.path.insert(0, str(ROOT / 'src/engine/cpu_auditor/shared_service'))
            with (patch.dict(OPENCL_IMAGES, {'linux': {opencl_hash.upper(): 'AB' * 32}}),
                  patch.dict(TURING_IMAGES, {'linux': turing_hash.upper()}),
                  patch.dict(TURING_PROOF_MANIFESTS, {'linux': proof_hash.upper()}),
                  patch.object(builder, 'INPUT_BYTES', archive.stat().st_size),
                  patch.object(builder, 'INPUT_SHA', builder.sha(archive)),
                  patch('horizon_engine_capabilities.qualified_workers') as cuda,
                  patch('native_transport.verify')):
                runtime = builder.native_inputs(work, images)
                inventory = builder.write_inventory(runtime, builder.VERSIONS)
                self.assertEqual([entry.args[1] for entry in cuda.call_args_list], [86, 120, 75])
                gpu = next(component['files'] for component in inventory['components'] if component['id'] == 'gpu')
                rows = {file['path']: file['sha256'] for file in gpu}
                self.assertEqual(rows, {'bin/prime-gap-worker-sm86-k64': hashlib.sha256(data).hexdigest(),
                                        'lib/proof/linux/libproof.so': hashlib.sha256(library).hexdigest(),
                                        'lib/proof/linux/manifest.json': proof_hash,
                                        workers['opencl']: opencl_hash,
                                        workers['turing']: turing_hash})
                (runtime / 'EngineRuntime' / workers['opencl']).write_bytes(b'damaged')
                with self.assertRaises(ValueError):
                    builder.write_inventory(runtime, builder.VERSIONS)


if __name__=='__main__':unittest.main()
