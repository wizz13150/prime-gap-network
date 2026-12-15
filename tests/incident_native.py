"""M15. Compile the actual C++ units in an isolated directory. No Core or miner."""
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CORE = ROOT / 'wallet/riecoin-core-upstream-v2606/src'
TESTS = ROOT / 'tests'


def qt_prefix():
    if os.getenv('PGN_QT_PREFIX'):
        return Path(os.environ['PGN_QT_PREFIX'])
    cache = ROOT.parent / 'build-rr/CMakeCache.txt'
    if cache.exists():
        for line in cache.read_text(encoding="utf-8").splitlines():
            if line.startswith("Qt6_DIR:PATH="):
                return Path(line.split("=", 1)[1]).parents[2]
    return Path('/usr')


def build(source, folder, extra=(), includes=()):
    prefix = qt_prefix()
    env = os.environ.copy()
    env.update(QT_QPA_PLATFORM='offscreen', TEMP=str(folder), TMP=str(folder), TMPDIR=str(folder),
               PATH=str(prefix/'bin')+os.pathsep+env['PATH'])
    if (prefix / 'share/qt6/plugins').is_dir():
        env['QT_PLUGIN_PATH'] = str(prefix / 'share/qt6/plugins')
    gxx = shutil.which(os.environ.get('CXX', 'g++'), path=env['PATH'])
    if not gxx:
        raise RuntimeError("Compilateur C++ absent")
    qt = prefix/'include/qt6'
    modules = ['Widgets','Network','Gui','Core']
    if not qt.is_dir() and sys.platform == 'linux':
        flags = subprocess.check_output(['pkg-config','--cflags','--libs',*['Qt6'+m for m in modules]],text=True).split()
    else:
        flags = ['-I'+str(qt), *['-I'+str(qt/('Qt'+m)) for m in modules],
                 *['-DQT_'+m.upper()+'_LIB' for m in modules], '-L'+str(prefix/'lib'),
                 *['-lQt6'+m for m in modules]]
    exe = folder / ('probe.exe' if os.name == 'nt' else 'probe')
    cmd = [gxx,'-std=c++20','-O0','-g0','-ffunction-sections','-fdata-sections',
           *['-I'+str(directory) for directory in includes], '-I'+str(ROOT/'src'), '-I'+str(ROOT/'src/ui/render'), '-I'+str(CORE), str(source),
           *map(str,extra), '-Wl,--gc-sections', *flags, '-o',str(exe)]
    print('Compilation', source.name, file=sys.stderr, flush=True)
    subprocess.run(cmd, check=True, env=env, cwd=folder, timeout=360)
    return exe, env


def loopback_fixture(folder):
    # The Qt test starts only its local in-process doubles.
    from datetime import datetime, timezone, timedelta
    from ipaddress import ip_address
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization as ser
    from cryptography.hazmat.primitives.asymmetric import ec
    name = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, "localhost")])
    now = datetime.now(timezone.utc)
    pair = ec.generate_private_key(ec.SECP256R1())
    san = x509.SubjectAlternativeName([x509.DNSName('localhost'), x509.IPAddress(ip_address('127.0.0.1'))])
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name).serial_number(42)
            .not_valid_before(now-timedelta(hours=1)).not_valid_after(now+timedelta(days=1))
            .public_key(pair.public_key()).add_extension(san,False).sign(pair,hashes.SHA256()))
    pub, pem = folder/'localhost.crt',folder/'local.pem'
    pub.write_bytes(cert.public_bytes(ser.Encoding.PEM))
    pem.write_bytes(pair.private_bytes(ser.Encoding.PEM,ser.PrivateFormat.TraditionalOpenSSL,ser.NoEncryption()))
    return pub,pem


def native(name):
    """Run only isolated, fixture-based test binaries."""
    source = TESTS/name
    # The unmerged M4 coldStart fixture needs its matching presentation headers.
    extra = []
    if name.startswith('network_work_') or name == 'network_mining_core_summary_test.cpp':
        extra += [ROOT/'src/booking/decimal_range.cpp', ROOT/'src/ui/scientific_coverage_presentation.cpp']
    if name == 'full_node_settings_test.cpp':
        extra += [ROOT/'src/wallet/core_profile.cpp']
    if name == 'live_gpu_sampler_test.cpp':
        # Compile the actual canvas and sampler. Link the support libraries built by CMake.
        directory=Path(os.getenv("PGN_CMAKE_BUILD",ROOT.parent/"build-rr")).resolve()
        components="mining-ui wallet-runtime mining-model catalog-projection source-history booking scientific-archive verification-journal-reader exact-rpc-money"
        libs=[directory/("libpgn-"+n+".a") for n in components.split()]
        extra += [ROOT/'src/ui/mining_canvas.cpp',"-Wl,--start-group",*libs,"-Wl,--end-group",
                  "-L"+str(qt_prefix()/"lib"),"-lQt6Concurrent","-lsqlite3","-lz"]
        if os.name=="nt":
            extra.extend("-ld3d11 -ldxgi -ldxguid -ld3d12 -lws2_32 -lmpr -luserenv".split())
    with tempfile.TemporaryDirectory() as d:
        folder = Path(d)
        includes=[]
        if name=='network_work_pager_test.cpp' and '--cold' in sys.argv[2:]:
            for rel in ('tests/'+name,'src/ui/network_work_view.h','src/wallet/public_work_merge.h'):
                local=folder/rel
                local.parent.mkdir(exist_ok=True,parents=True)
                local.write_bytes(subprocess.check_output(['git','show','2799647:'+rel],cwd=ROOT))
            source=folder/'tests'/name
            includes=[folder/'src']
        exe, env = build(source,folder,extra,includes)
        args = loopback_fixture(folder) if name=="work_view_all_nodes_test.cpp" else []
        subprocess.run([exe,*args], cwd=d, env=env, timeout=300, check=True)


if __name__ == '__main__':
    native(sys.argv[1])
