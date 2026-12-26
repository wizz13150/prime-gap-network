"""Render the Mining data paths in Qt without attaching an engine or transport."""
from functools import lru_cache
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

import incident_native as native

HERE = Path(__file__).resolve().parent
SRC = native.ROOT / 'src'


def _section(text, first, end):
    start = text.index(first)
    return text[start:text.index(end, start)]


def _source():
    # Keep both production subscriptions and the code that processes replies.
    # Only the I/O below these methods is replaced with in-memory Qt replies.
    app = (SRC / 'app/main.cpp').read_text(encoding='utf-8')
    light = (SRC / 'app/horizon_light_status.h').read_text(encoding='utf-8')
    source = (HERE / 'incident_mining_screen.cpp').read_text(encoding='utf-8')
    return (source.replace('/* READY */', _section(light, 'bool ready() const', 'QString verifiedTip()'))
            .replace('/* HEAD */', _section(light, 'void refreshHead()', 'void refreshAuditBacklog()'))
            .replace('/* METRICS */', _section(light, 'void refreshMetrics()', 'struct Endpoint {'))
            .replace('/* STATUS */', _section(light, 'struct HeadStatus {', 'QNetworkAccessManager m_network;'))
            .replace('/* SUBSCRIBE */', _section(app, 'lightStatus->onHead=[miningResults,installedGenesis,homeFeed',
                                               '\n  }\n  // In a short window'))
            .replace('/* ADDRESS */', _section(app, 'else if(!lightWorker->running()&&!firstRunWallet())',
                                             '\n      }else{')))


def _clock(folder):
    # The resident job, search accumulator and UI have independent clocks.
    # Neither a physical process nor a device is created.
    paths = [str(SRC / p) for p in ('engine/gold', 'engine/runtime_host', 'engine/shared_composite', 'protocol')]
    with patch.object(sys, 'path', paths + sys.path):
        from horizon_engine_host import EngineService, WorkRates
        from light_owned_progress import OwnedTicketProgress
        from pgn_resident import JobClock

    desk = OwnedTicketProgress(folder, None, lambda *args, **kwargs: None)
    engine = EngineService.__new__(EngineService)
    received = []
    engine.observer = received.append
    engine.rates = WorkRates()
    engine.rates.elapsed = 101  # resident statistics cover other work
    store = SimpleNamespace(folder=folder, gaps=SimpleNamespace(projection=SimpleNamespace(value={})))
    job = SimpleNamespace(birth=1, wait=lambda: None)

    def start(ticket):
        work = dict(ticket=ticket * 64, request_id='c' * 64, range='40' if ticket == 'a' else '41',
                    start=str(2**68), length='1000', genesis='f' * 64)
        desk.announce('computing', work)
        store.meta = dict(configuration=dict(ticket_id=work['ticket']), positions=0, tests=0, active_seconds=0)

    def sample(seconds, state='SEARCHING'):
        engine.publish(store, state, search_seconds=seconds)
        data = received[-1]
        return dict(desk.frame, phase='computing', positions=data['positions'],
                    **desk.native_measurements(folder, data))

    start('a')
    with patch('pgn_resident.time.monotonic', return_value=0) as ticks:
        ticks.return_value = 40  # audit finished before this search starts
        clock = JobClock(job, ticks(), None)
        ticks.return_value = 53
        store.meta['positions'] = 300
        first = sample(store.meta['active_seconds'] + clock.elapsed())
        store.meta['active_seconds'] = clock.finish()[0]
        paused = sample(None, 'PAUSED')
        ticks.return_value = 127  # idle time, then a different audit
        clock = JobClock(job, ticks(), None)
        resumed = sample(store.meta['active_seconds'] + clock.elapsed())
        ticks.return_value += 6
        store.meta['positions'] = 600
        later = sample(store.meta['active_seconds'] + clock.elapsed())
        start('b')
        following = sample(None)
    return [first, paused, resumed, later, following]


@lru_cache(maxsize=4)
def readings(*sections):
    sections = sections or ('history',)
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp).resolve()
        source = folder / 'mining-screen.cpp'
        source.write_text(_source(), encoding='utf-8')
        exe, env = native.build(source, folder, extra=['-L'+str(native.qt_prefix()/'lib'),
                                                       '-lQt6Concurrent', '-lsqlite3'])
        env.update(HOME=str(folder), USERPROFILE=str(folder), APPDATA=str(folder),
                   LOCALAPPDATA=str(folder), XDG_CONFIG_HOME=str(folder), XDG_DATA_HOME=str(folder),
                   XDG_CACHE_HOME=str(folder), PGN_HORIZON_HOME=str(folder))
        observations = {}
        for section in sections:
            frames = _clock(folder) if section == 'clock' else []
            packet = json.dumps(frames).encode('utf-8')
            raw = subprocess.check_output([exe, section], cwd=folder, env=env, input=packet, timeout=30)
            observations.update(json.loads(raw))
        return observations


if __name__ == '__main__':
    print(json.dumps(readings('rates', 'clock', 'history', 'network'), indent=2, ensure_ascii=False))
