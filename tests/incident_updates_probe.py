"""Compile small, unmodified production code regions with inert I/O providers only.

No Horizon binary is started. A missing compiler, missing extraction boundary
or build error must be reported independently from an expected failure.
Use PGN_QT_PREFIX (Qt6 MinGW prefix) or the installed Qt6 via pkg-config.
"""
from functools import lru_cache
import atexit
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
SRC = HERE.parent / 'src'


def region(file, start, stop, after=''):
    source = (SRC / file).read_text('utf-8-sig')
    a = source.index(start, source.index(after) + len(after))
    b = source.index(stop, a + len(start))
    return source[a:b].strip() + '\n'


@lru_cache(maxsize=1)
def cache():
    directory = os.environ.get('PGN_TEST_CACHE')
    if directory:
        path = Path(directory)
        path.mkdir(parents=True, exist_ok=True)
        return path
    tmp = tempfile.TemporaryDirectory(prefix='pgn-test-')
    atexit.register(tmp.cleanup)
    return Path(tmp.name)


def gpu_source():
    worker = 'app/horizon_light_worker.h'
    main = 'app/main.cpp'
    template = (HERE / 'incident_updates_gpu.cpp').read_text('utf-8')
    parts = {
        'profile': region('app/horizon_light_configuration.h', 'inline QString lightProfileGpu(',
                          'inline QProcessEnvironment lightLaunchEnvironment('),
        'worker': region(worker, 'bool configured() const', 'int firstRestartMs') +
                  region(worker, 'void waitForNode(', 'QString m_state;'),
        'finished': region(worker, 'const bool clean = status == QProcess::NormalExit', '\n        });'),
        'controls': (SRC/'ui/mining_control_binding.h').read_text('utf-8-sig').split('namespace pgn::ui {', 1)[1].rsplit('}', 1)[0],
        'request': region(main, 'const auto requestLightMining=', 'const auto localHost='),
        'timeout': region(main, 'const bool expired=device->deviceId.isEmpty()&&std::any_of(pendingUpdateResume', '\n   });'),
        'reconnect': region(main, 'canvas->setProperty("pgn_worker_reconnect_delay_ms"', 'if(!pendingControl->isEmpty())',
                            'lightWorker->onReconnecting='),
        'click': region(main, 'const bool miningCard=pgn::isMiningCardIdentity(', '\n   });',
                        'pgn::ui::bindMiningResourceControls(canvas,[canvas,lightWorker'),
        'missing': region(main, 'if(!sample){', 'pgn::ui::presentResources(canvas,*sample);',
                          'auto sample=pgn::app::miningHardwareSnapshot(value);'),
        'scan': region(main, 'int profileArchitecture=0;', 'pgn->present(pgn::ui::miningCardStates(canvas));'),
    }
    for key, body in parts.items():
        template = template.replace('//@' + key, body)
    if '//@' in template:
        raise ValueError('incomplete GPU probe')
    return template


def aux_source():
    service = 'update/component_update_service.cpp'
    dialog = 'ui/component_versions_dialog.cpp'
    canvas = 'ui/mining_canvas.cpp'
    sampler = 'app/live_gpu_sampler.h'
    profile = 'app/horizon_portable_social.h'
    template = (HERE / 'incident_updates_aux.cpp').read_text('utf-8')
    workview = 'ui/network_work_view.h'
    parts = {
        'binding': region(workview, 'inline bool workRowForRequest(', 'inline bool workRowForLease('),
        'staged': region(workview, 'static bool stagedReport(', 'bool pageConflict('),
        'leases': region(workview, 'const auto leases=value.value("leases").toArray();',
                         'const auto field=[guard]', 'auto consume=[guard,id,generation]'),
        'range': region(workview, 'const auto first=lease.value("start").toString(),last=',
                        '{const auto issued=guard->issuedFor(', 'const auto field=[guard]'),
        'update': region(service, 'bool componentUpdateNeedsRecovery(', 'std::optional<qint64> componentUpdateInstalledSequence('),
        'dialog': region(dialog, 'const auto genesis=context_.genesisHash.isEmpty()', 'previousVersion_=recoveryNeeded_', 'void ComponentVersionsDialog::updateRecovery()'),
        'notice': region('app/main.cpp', 'const auto print=pgn::update::componentUpdateRollbackFingerprint(', '\n });'),
        'live': region(canvas, 'static constexpr qint64 kLiveValueMaxAgeMs', 'void setTargetCurve('),
        'tick': region(sampler, 'static constexpr qint64 kSilentMs', 'LiveGpuSampler(QWidget*') +
                region(sampler, 'struct Row{', 'void start(){') +
                region(sampler, 'void failed(){', 'QPointer<QWidget> m_canvas;'),
        'portable': region(profile, 'class PortableSocialProfile final', 'bool available() const') +
                    region(profile, 'bool configured() const', 'void prepareExisting()') +
                    region(profile, 'void createOrImport(', 'void renew(') +
                    region(profile, 'void copyCode(', 'void sign(') +
                    region(profile, 'QString genesis_;', 'QString vault('),
    }
    for key, body in parts.items():
        template = template.replace('//@' + key, body)
    return template


def surface_source():
    interface = 'ui/web/pages.h'
    surface = 'ui/web/audit_surface.cpp'
    view = 'ui/audit_animation_view.cpp'
    template = (HERE / 'incident_updates_surface.cpp').read_text('utf-8')
    parts = {
        'signals': region(interface, 'std::function<void()> onReady', 'virtual QWidget* widget()'),
        'dispatch': region(surface, 'void fail(const QString& error)', 'AuditPage* page_'),
        'console': region(surface, 'constexpr auto prefix = "pgn-audit:";', '\n    }', 'void javaScriptConsoleMessage('),
        'timer': region(surface, 'QTimer::singleShot(20000, this,', '\n    }'),
        'connect': region(view, 'impl_->surface->onReady=[this]', '\n }else'),
        'height': region(view, 'd.reset=false;d.last=view;', 'const auto rows=auditAnimationRows(view);'),
        'success': region(view, 'guard->setProperty("pgn_audit_animation_global_jobs"', 'guard->setProperty("pgn_audit_animation_live_jobs"'),
    }
    for key, body in parts.items():
        template = template.replace('//@' + key, body)
    return template


@lru_cache(maxsize=3)
def build(name):
    source = {'gpu': gpu_source, 'surface': surface_source, 'aux': aux_source}[name]()
    env = os.environ.copy()
    if env.get('PGN_QT_PREFIX'):
        prefix = Path(env['PGN_QT_PREFIX'])
        inc = prefix / 'include'
        if (inc / 'qt6').exists():
            inc /= 'qt6'
        env['PATH'] = str(prefix/'bin') + os.pathsep + env['PATH']
        compiler = shutil.which('g++', path=env['PATH'])
        flags = ['-I'+str(inc), '-I'+str(prefix/'include'), '-I'+str(inc/'QtCore'), '-L'+str(prefix/'lib'), '-lQt6Core']
    else:
        compiler = shutil.which('g++')
        flags = shlex.split(subprocess.check_output(['pkg-config', '--cflags', '--libs', 'Qt6Core'], text=True))
    if not compiler:
        raise RuntimeError('Qt6 C++ compiler required')
    flags.append('-I' + str(SRC))
    headers = ['app/horizon_update_selector.h', 'update/code_file_digest.h']
    if name == 'aux':
        headers.extend(['ui/public_profile_store.h', 'ui/position_formats.h',
                        'booking/decimal_range.cpp', 'booking/decimal_range.h'])
    for header in headers:
        source += '\n// ' + hashlib.sha256((SRC / header).read_bytes()).hexdigest()
    source_bytes = source.encode()
    tag = hashlib.sha256(source_bytes + repr([compiler, flags]).encode()).hexdigest()[:20]
    folder = cache()
    target = folder / ('m15-' + name + '-' + tag + ('.exe' if os.name == 'nt' else ''))
    if not target.is_file():
        with tempfile.TemporaryDirectory(dir=folder) as temp:
            path = Path(temp)
            cpp = path / 'test.cpp'
            cpp.write_bytes(source_bytes)
            program = path / target.name
            cmd = [compiler, '-std=c++20', '-O0', '-g0', '-DQT_CORE_LIB', str(cpp), *flags, '-o', str(program)]
            cp = subprocess.run(cmd, cwd=path, env=env, capture_output=True, timeout=180)
            if cp.returncode:
                raise RuntimeError(cp.stderr.decode(errors='replace')[:3200])
            if not target.exists():
                try:
                    os.link(program, target)
                except FileExistsError:
                    pass
    return target, env


def run_probe(name, **scenario):
    exe, env = build(name)
    result = subprocess.run([str(exe)], input=json.dumps(scenario).encode(), env=env,
                            capture_output=True, timeout=15, check=True)
    return json.loads(result.stdout)


A = 'GPU-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa'
B = 'GPU-bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb'
C = 'GPU-cccccccc-cccc-cccc-cccc-cccccccccccc'
SMALL = dict(id=A, implementation_architecture=86, memory_total_bytes='8192')
LARGE = dict(id=B, implementation_architecture=120, memory_total_bytes='24576')
OTHER = dict(id=C, implementation_architecture=70, memory_total_bytes='65536')
BOTH = [SMALL, LARGE]
CPU = dict(kind='cpu', device='CPU')
SAVE_A = dict(kind='gpu', device=A)


def scan(*devices, ms=0):
    return dict(scan=list(devices) or BOTH, ms=ms)


def on(device):
    return dict(card=device, on=True)


def off(device):
    return dict(card=device, on=False)


def gpu(*events, **kw):
    return run_probe('gpu', events=events, **kw)


def start_b():
    """A is mining. Select B, acknowledge A's stop, poll twice."""
    return [scan(), on(A), on(B), {'exit': 'stopped'}, scan(), scan()]


def wanted(state):
    return {gpu for gpu, value in state['intents'].items() if value.get('wanted')}
