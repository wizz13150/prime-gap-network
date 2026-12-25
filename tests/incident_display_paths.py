"""R25–R28. Qt event-path probes isolated from live services and devices."""
from functools import lru_cache
import json
import os
from pathlib import Path
import subprocess
import tempfile

import incident_native as native
from incident_work_views import social_view_inputs

HERE = Path(__file__).parent.resolve()
SRC = native.ROOT / 'src'
BUILD = Path(os.getenv('PGN_CMAKE_BUILD', native.ROOT.parent/'build-rr')).resolve()


def run(cpp, modes, extra=(), overlay=None, source=None, payload=None):
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp).resolve()
        src = folder/cpp
        src.write_text(source if source is not None else (HERE/cpp).read_text(encoding='utf-8'), encoding='utf-8')
        for name, text in (overlay or {}).items():
            file = folder/name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(text, encoding='utf-8')
        units = [folder/p if isinstance(p,str) and p in (overlay or {}) else p for p in extra]
        exe, env = native.build(src,folder,extra=units,includes=[folder,SRC/'ui'])
        result = {}
        for mode in modes:
            home = folder/mode
            home.mkdir()
            env.update({k: str(home) for k in ['HOME','USERPROFILE','APPDATA','LOCALAPPDATA',
                        'XDG_CONFIG_HOME','XDG_DATA_HOME','XDG_CACHE_HOME','PGN_HORIZON_HOME']})
            if payload is not None:
                (home/'replay.json').write_text(json.dumps(payload[mode]), encoding='utf-8')
            data = subprocess.check_output([exe, mode], cwd=home, env=env, timeout=30)
            result[mode] = json.loads(data)
        return result


@lru_cache(maxsize=1)
def devices():
    names = ('mining-ui wallet-runtime mining-model catalog-projection source-history '
             'booking scientific-archive verification-journal-reader exact-rpc-money')
    libraries = [BUILD/('libpgn-'+name+'.a') for name in names.split()]
    extra = ['canvas.cpp','-Wl,--start-group',*libraries,'-Wl,--end-group',
             '-L'+str(native.qt_prefix()/'lib'),'-lQt6Concurrent','-lz','-lsqlite3']
    if os.name == 'nt':
        extra += '-ld3d11 -ldxgi -ldxguid -ld3d12 -lws2_32 -lmpr -luserenv'.split()
    code = (SRC/'ui/mining_canvas.cpp').read_text(encoding='utf-8')
    # The historical exception used one specific device ID. Count any initial
    # expansion without ever storing, reading back or relying on a real ID.
    cursor = code.index('settings.endGroup();',code.index('frontier/device-card-collapsed-v3'))
    code = code[:cursor] + 'setProperty("fixture_expanded",int(m_collapsedDevices.values().count(false)));\n' + code[cursor:]
    return run('incident_card_size.cpp',('first','second','saved'),extra,{'canvas.cpp':code})


def frame_source():
    header = (SRC/'ui/render/horizon_native_frame.h').read_text(encoding='utf-8')
    # The hide button of the title bar places its own window: not part of this scene.
    header = header[:header.index('// Place of a fourth caption button')]
    begin = header.index('    const HWND handle =')
    end = header.index('    if (!setAttribute) return;',begin)
    # Keep Qt's event filter and the dark caption commands. Replace only the HWND,
    # icon/loader setup and the three desktop calls. No desktop window is targeted.
    header = (header[:begin]+'    const HWND handle=scene::handle;\n'
              '    const auto setAttribute=&scene::attribute;\n'+header[end:])
    if header.count('SetWindowPos(')!=1 or header.count('RedrawWindow(')!=1:
        raise ValueError('Recheck the native frame simulation boundary')
    header = header.replace('SetWindowPos(', 'scene::position(').replace('RedrawWindow(', 'scene::repaint(')
    main = (SRC/'app/main.cpp').read_text(encoding='utf-8')
    start = main.index('new HorizonNativeFrameTheme(&app);')
    return ((HERE/'incident_dark_frame.cpp').read_text(encoding='utf-8')
            .replace('/* THEME */',header)
            .replace('/* INSTALL */',main[start:main.index(';',start)+1]))


@lru_cache(maxsize=1)
def frame():
    return run('incident_dark_frame.cpp',('modern','fallback'),source=frame_source())


@lru_cache(maxsize=1)
def rankings():
    return run('incident_first_ranking.cpp',('before','after','preload'),social_view_inputs())


@lru_cache(maxsize=1)
def bursts():
    from test_presentation_snapshot import Fixture, stream
    import time

    # Identity and SQLite data come from the offline presentation fixture.
    # No worker is started. The held list is oldest first (Session.held_finds).
    with tempfile.TemporaryDirectory() as tmp:
        fixture = Fixture(Path(tmp))
        start = 150_000_000_000_000_000_000
        gaps = [1008, 1180, 1090, 956, 960, 962]
        finds = [[str(start+200001+i*10000), str(start+200001+i*10000+gap)]
                 for i, gap in enumerate(gaps)]
        original = fixture.path.read_bytes()

        def recording(schedule):
            packets = []
            for sequence, count in enumerate(schedule, 1):
                status = dict(ticket_id='a'*64, phase='SEARCHING', speed_rate=1e9,
                              positions=str(200000+count*10000),
                              live_finds=finds[:count], sample_monotonic_ns=str(time.monotonic_ns()))
                (fixture.folder/'engine-status.json').write_text(json.dumps(status), encoding='utf-8')
                packet = stream.ticket_frame(fixture.folder, sequence, 42)
                packet.update(work_role='search', source_device='GPU-fixture')
                packets.append(packet)
            return packets

        recordings = {'regular': recording([0,1,2,3,4,5,6]),
                      'burst': recording([0,3,3,6,6])}
        if fixture.path.read_bytes() != original:
            raise AssertionError('The presentation stream changed the durable index')
    header = (SRC/'ui/mining_ticket_progress.h').read_text(encoding='utf-8')
    marker = ' explicit MiningTicketProgress(QWidget* parent=nullptr);'
    header = header.replace(marker, marker + '''
 const GapFlowModel& fixtureFlow()const{return flow_;}
 const QJsonObject& fixtureFrame()const{return frame_;}''')
    return run('incident_burst.cpp', tuple(recordings),
               ['-L'+str(native.qt_prefix()/'lib'),'-lQt6Concurrent','-lsqlite3'],
               {'ui/mining_ticket_progress.h':header},payload=recordings)
