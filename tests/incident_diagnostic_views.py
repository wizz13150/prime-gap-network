"""Read-only diagnostic entry points. No active node, wallet, network or miner."""
from functools import lru_cache
import json
from pathlib import Path
import subprocess
import tempfile

import incident_native as native
from incident_work_views import social_view_inputs

HERE = Path(__file__).parent.resolve()
SRC = native.ROOT/'src'


def observe(source, scenes, units=(), setup=None, code=None, overlay=None, arguments=()):
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp).resolve()
        src = base/source
        src.write_text(code if code is not None else (HERE/source).read_text(encoding='utf-8'), encoding='utf-8')
        for path, content in (overlay or {}).items():
            f = base/path
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_text(content, encoding='utf-8')
        exe, env = native.build(src, base, extra=units, includes=[base, SRC/'ui', SRC/'app'])
        results = {}
        for case in scenes:
            home = base/str(case)
            home.mkdir()
            env.update({k: str(home) for k in ['HOME','USERPROFILE','APPDATA','LOCALAPPDATA',
                        'XDG_CONFIG_HOME','XDG_DATA_HOME','XDG_CACHE_HOME','PGN_HORIZON_HOME']})
            env['QT_SCALE_FACTOR'] = str(case) if isinstance(case,(int,float)) else '1'
            if setup:
                setup(home)
            results[case] = json.loads(subprocess.check_output([exe, *arguments], cwd=home, env=env, timeout=30))
        return results


def public_certificates(home):
    # Existing public-only test certificates. No key material or TLS connection.
    import re
    for name, fixture in [('expected', 'diagnostics_test.cpp'), ('other', 'gateway_identity_test.cpp')]:
        text = (native.TESTS/fixture).read_text(encoding='utf-8')
        cert = re.search(r'-----BEGIN CERTIFICATE-----(.*?)-----END CERTIFICATE-----', text, re.S)
        data = re.sub(r'["\s]', '', cert[1].replace('\\n', ''))
        (home/(name+'.pem')).write_text('-----BEGIN CERTIFICATE-----\n'+data+
                                        '\n-----END CERTIFICATE-----\n', encoding='ascii')

def diagnostics_source():
    probe = (SRC/'diagnostics/node_probe.cpp').read_text(encoding='utf-8')
    # Keep the real NET-02 callbacks. Substitute only the reply with a fixed
    # certificate and inert TLS signals. No manager, lookup or request exists.
    helpers = probe[probe.index('QJsonObject certificateOf('):probe.index('} // namespace\n')]
    helpers = helpers.replace('QNetworkReply', 'RecordedReply')
    begin = probe.index('    const auto ignored =',probe.index('void NodeProbe::status('))
    handlers = probe[begin:probe.index('    connect(reply, &QNetworkReply::downloadProgress',begin)]
    # Keep the name predicate without collecting this computer's inventory.
    inventory = (SRC/'diagnostics/system_inventory.cpp').read_text(encoding='utf-8')
    start = inventory.index('bool pgnProgram(')
    program_name = inventory[start:inventory.index('qint64 ownMemoryBytes(', start)]
    return ((HERE/'incident_diagnostic_inputs.cpp').read_text(encoding='utf-8')
            .replace('/* CALLBACKS */',handlers.replace('    connect(', '    QObject::connect('))
            .replace('/* CERTIFICATE FUNCTIONS */',helpers)
            .replace('/* PROGRAM NAME */', program_name))


@lru_cache(maxsize=1)
def readings():
    diagnostics = SRC/'diagnostics'
    units = [diagnostics/name for name in ('checks.cpp', 'miner_inventory.cpp', 'redaction.cpp')]
    return observe('incident_diagnostic_inputs.cpp', ['offline'], units,
                   public_certificates, diagnostics_source())['offline']


def social_source():
    app = (SRC/'app/main.cpp').read_text(encoding='utf-8')
    begin = app.index('auto* top=new QFrame(shell);top->setObjectName("horizonCoinNavigation")')
    tabs = 'QWidget* shell=nullptr;\n' + app[begin:app.index('auto* homeFeed=',begin)]  # the feed of Home has its own test
    begin = app.index('auto* pgn=new MiningStatusButton(',begin)
    tabs += app[begin:app.index('\n',app.index('auto* walletButton=',begin))]
    begin = app.index('walletButton->setFixedHeight(33);topBox->addWidget(walletButton);')
    tabs += '\n' + app[begin:app.index('topBox->addStretch(1);',begin)]
    return (HERE/'incident_social_identity.cpp').read_text(encoding='utf-8').replace('/* TABS */',tabs)


@lru_cache(maxsize=3)
def social(section='all'):
    return observe('incident_social_identity.cpp', [1, 1.25, 1.5, 2], social_view_inputs(), code=social_source(),
                   arguments=(section,))
