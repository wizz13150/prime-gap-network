"""AGC/F08. Eligibility decisions only. Never substitutes for hardware qualification."""
from functools import lru_cache
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

import incident_native as native

HERE = Path(__file__).parent.resolve()
SRC = native.ROOT/'src'
HOST = SRC/'engine/runtime_host'
CUDA = SRC/'engine/prime_gap_native'
sys.path.insert(0,str(HOST))
try:
    import horizon_engine_capabilities as images
    import horizon_hardware_probe as hardware
    import horizon_local_runtime as runtime
finally:
    sys.path.pop(0)


MODELS = {
    'pascal': ('GeForce GTX 1080 Ti','6.1',11264),
    'volta': ('TITAN V','7.0',12288),
    'turing': ('GeForce RTX 2080 Ti','7.5',11264),
    'ampere': ('GeForce RTX 3090','8.6',24576),
    'ada': ('GeForce RTX 4070','8.9',8192),
    'blackwell': ('GeForce RTX 5090','12.0',32768),
    'unknown': ('GeForce RTX 4070','N/A',65536),
}


def inventory(models=MODELS):
    rows = []
    for i, (name, cc, memory) in enumerate(models.values(),1):
        rows.append(f'GPU-aaaaaaaa-aaaa-aaaa-aaaa-{i:012d},"{name}",{cc},580,{memory},0,0,N/A,N/A,40,1500,5001')
    fake = SimpleNamespace(returncode=0,stdout='\n'.join(rows)+'\n')
    with patch.object(hardware.subprocess,'run',return_value=fake) as capture:
        sample = hardware.probe(program='fixture-only')
    capture.assert_called_once()
    if not sample['available'] or len(sample['devices'])!=len(rows):
        raise AssertionError('The fixture inventory must be complete')
    return dict(zip(models,sample['devices']))


def fixture_code():
    app = (SRC/'app/main.cpp').read_text(encoding='utf-8')
    controls = (SRC/'ui/mining_control_binding.h').read_text(encoding='utf-8')
    worker = (CUDA/'search_worker.cu').read_text(encoding='utf-8')
    def part(text,start,stop):
        begin = text.index(start)
        return text[begin:text.index(stop,begin)]
    code = (HERE/'incident_gpu_admission.cpp').read_text(encoding='utf-8')
    # Both control functions use only QObject dynamic properties. No QWidget is instantiated.
    controls = controls[controls.index('namespace pgn::ui'):].replace('QWidget*','QObject*')
    pick = part(app,'if(profileGpu.isEmpty()&&environment.value("PGN_HORIZON_LIGHT_PROFILE").isEmpty()){',
                '// Keep a running worker attached while its own allocations affect discovery.')
    register = part(app,'canvas->setProperty("pgn_managed_source_device",device->deviceId);',
                    '// Voie B: the architecture and the name of every card').rsplit('{', 1)[0]
    start = app.index('canvas->setProperty("pgn_source_only_control",true);')
    initial = app[start:app.index(';',start)+1]
    following = app[start+len(initial):].lstrip()
    if following.startswith('canvas->setProperty("pgn_gpu_only_control",'):
        initial += following[:following.index(';')+1]
    logic = part(worker,'static std::string jsonString(const char *text)', 'struct PgnHostTables')
    release = (SRC/'mining/prime_gap_engine.cpp').read_text(encoding='utf-8')
    code = code.replace('/* RELEASE */',part(release,'QString primeGapSourceManifest()',
                                            'QHash<QString,QString> primeGapRuntimePins('))
    return (code.replace('/* NATIVE */',logic).replace('/* CONTROLS */',controls)
            .replace('/* INITIAL */',initial).replace('/* PICK */',pick).replace('/* REGISTER */',register))


@lru_cache(maxsize=1)
def observe():
    devices = inventory()
    native_cases = dict(devices)
    native_cases['volta'] = dict(devices['volta'],shared=98304)
    native_cases['less'] = dict(devices['ada'],shared=99023)
    native_cases['voltaBudget'] = dict(devices['ada'],shared=98304)
    native_cases['unmapped'] = dict(devices['ada'],mapped=False)
    native_cases['smallBlock'] = dict(devices['ada'],threads=511)
    old = [devices[key] for key in ('pascal','volta','turing','unknown')]
    light = {key:dict(devices=[row]) for key,row in devices.items()}
    for key in ('volta','ada'):
        resume = [dict(kind='gpu',device=devices[key]['id'])]
        light[key+'Resume'] = dict(devices=list(devices.values()),resume=resume)
    light['legacy'] = dict(devices=old)
    light['mixed'] = dict(devices=[*old, devices['ada']])
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work).resolve()
        src = folder/'incident_gpu_admission.cpp'
        src.write_text(fixture_code(),encoding='utf-8')
        pins = [v for (platform, arch),v in images.IMAGES.items() if platform=='windows']
        payload = dict(native=native_cases,light=light,images=[*pins,'0'*64])
        (folder/'facts.json').write_text(json.dumps(payload),encoding='utf-8')
        exe, env = native.build(src,folder)
        run = subprocess.run([exe],cwd=folder,env=env,capture_output=True,timeout=20,check=True)
        *lines, result = [json.loads(line) for line in run.stdout.splitlines()]
        reports = dict(zip(result['order'], lines, strict=True))
        result['reported'] = {name:report['devices'][0] for name,report in reports.items()}
        result['devices'] = devices
        return result


@lru_cache(maxsize=1)
def build_plan():
    # The builder authenticates the real sources. A private dummy proof file is
    # only a fixture for --dry-run. Never invoke a compiler or create a worker.
    from contextlib import redirect_stdout
    import importlib.util
    import io
    spec = importlib.util.spec_from_file_location('offline_cuda_builder', native.ROOT/'tools/build_native_cuda.py')
    builder = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(builder)
    with tempfile.TemporaryDirectory() as work:
        root = Path(work).resolve()
        proof = root/'proof'
        proof.mkdir()
        payload = b'non-executable dry-run fixture'
        (proof/'fixture.a').write_bytes(payload)
        manifest = {'libraries':[{'file':'fixture.a', 'bytes':len(payload),
                                  'sha256':hashlib.sha256(payload).hexdigest()}]}
        (proof/'manifest.json').write_text(json.dumps(manifest),encoding='utf-8')
        target = root/'plan'
        args = ['build_native_cuda.py','--output',str(target),'--proof-runtime',str(proof),'--dry-run']
        stream = io.StringIO()
        with patch.object(sys,'argv',args), patch.object(builder.shutil,'which',return_value=None), \
             patch.object(builder.subprocess,'run',side_effect=AssertionError('No CUDA tool allowed')), \
             redirect_stdout(stream):
            builder.main()
        if any(target.iterdir()):
            raise AssertionError('The dry run must not produce an executable')
        return json.loads(stream.getvalue()),builder.SOURCE_ID.upper()


def prepare(names, artifact='absent'):
    # No module_checker override. A missing, changed or unqualified worker must
    # fail in the production reader before it can create a usable profile.
    from test_runtime_local_profile import Rpc
    with tempfile.TemporaryDirectory() as work:
        root = Path(work).resolve()
        suffix = '.exe' if os.name=='nt' else ''
        (root/'network').mkdir()
        (root/'network'/('horizon-engine-host'+suffix)).write_bytes(b'not executable')
        connection = dict(schema='PGN_CORE_LOCAL_CONNECTION_V1',genesis='1'*64,rpc_port=48932,
                          wallet='test-wallet',cookie_file=str(root/'.cookie'))
        bootstrap = dict(schema='PGN_TESTNET_BOOTSTRAP_V1',genesis='1'*64,checkpoint=dict(height=1,hash='2'*64))
        (root/'network/bootstrap.json').write_text(json.dumps(bootstrap),encoding='utf-8')
        if artifact!='absent':
            (root/'bin').mkdir()
            binary = root/'bin'/('prime-gap-worker-sm86-k64'+suffix)
            binary.write_bytes(b'not a real or qualified worker')
            metadata = dict(schema='PGN_NATIVE_MODULE_METADATA_V1',resident_job_schema='SCOUT_RESIDENT_JOB_V1',
                            image_sha256=hashlib.sha256(binary.read_bytes()).hexdigest().upper(),
                            source_manifest_sha256=images.NATIVE_SOURCE,profile_k=64,build_arch=86,
                            gap_runtime_schema='PGN_NATIVE_GAP_RUNTIME_V1')
            binary.with_name(binary.name+'.module.json').write_text(json.dumps(metadata),encoding='utf-8')
            if artifact=='changed':
                binary.write_bytes(b'different inert bytes')
        rows = inventory()
        sample = dict(schema='PGN_LOCAL_HARDWARE_V1',available=True,devices=[rows[k] for k in names])
        return runtime.prepare(root,root/'state',connection,sample,rpc=Rpc())
