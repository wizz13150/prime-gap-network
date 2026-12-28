"""R21/R23. The real atlas and benchmark pages with synthetic events."""
from functools import lru_cache
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import incident_native as native

HERE = Path(__file__).parent.resolve()
SRC = native.ROOT / 'src'
SOCIAL_VIEW_SOURCES = tuple(SRC / name for name in (
    'ui/social_view.cpp', 'ui/social_access_dialog.cpp',
    'ui/social_forum_thread.cpp', 'social/social_core_service.cpp',
))


def social_view_inputs():
    build = os.getenv('PGN_CMAKE_BUILD')
    if build:
        archive = Path(build).resolve() / 'libpgn-social-view.a'
        if archive.is_file():
            return (archive,)
    return SOCIAL_VIEW_SOURCES


def part(text, first, stop):
    start = text.index(first)
    return text[start:text.index(stop, start)]


def probe(name, source, extras=(), modes=('',), headers=None):
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp).resolve()
        src = folder/name
        src.write_text(source, encoding='utf-8')
        for path, content in (headers or {}).items():
            file = folder/path
            file.parent.mkdir(exist_ok=True, parents=True)
            file.write_text(content, encoding='utf-8')
        exe, env = native.build(src, folder, extra=extras, includes=[folder,SRC/'ui'])
        if name == 'benchmark-view.cpp':
            prefix = native.qt_prefix()
            candidates = [prefix/'share/qt6/bin/rcc.exe', prefix/'lib/qt6/libexec/rcc',
                          prefix/'libexec/rcc', prefix/'bin/rcc']
            rcc = next((str(x) for x in candidates if x.is_file()), shutil.which('rcc', path=env['PATH']))
            if not rcc:
                raise RuntimeError('Qt 6 resource compiler unavailable')
            subprocess.run([rcc,'-binary',native.ROOT/'assets/pgn.qrc','-o',folder/'bench.rcc'],
                           cwd=folder, env=env, check=True, timeout=30)
        results = {}
        for mode in modes:
            home = folder/(mode or 'view')
            home.mkdir()
            env.update({k: str(home) for k in ['HOME','USERPROFILE','APPDATA','LOCALAPPDATA',
                        'XDG_CONFIG_HOME','XDG_DATA_HOME','XDG_CACHE_HOME','PGN_HORIZON_HOME']})
            data = subprocess.check_output([exe, mode], cwd=home, env=env, timeout=45)
            results[mode] = json.loads(data)
        return results


def benchmark_source():
    main = (SRC/'app/main.cpp').read_text(encoding='utf-8')
    engine = (SRC/'ui/engine_tools_view.cpp').read_text(encoding='utf-8')
    test = (native.TESTS/'benchmark_cpu_page_test.cpp').read_text(encoding='utf-8')
    test = test.replace('void start() override {}', 'void start() override { installFixtureClock(); }')
    call = 'createBenchmarkCpuPage(root_,{},{},cpuScroll)'
    if engine.count(call) != 1:
        raise ValueError('Check CPU transport fixture injection')
    return ((HERE/'incident_benchmark_view.cpp').read_text(encoding='utf-8')
            .replace('/* TRANSPORT */',part(test,'using namespace pgn::mining::bench;', 'int main(int argc,'))
            .replace('/* VIEW */',engine.replace(call,'createBenchmarkCpuPage(root_,fixtureTransport,{},cpuScroll)'))
            .replace('/* TAB */',part(main,'auto* benchmark=pgn::ui::createBenchmarkView(root,tabPages);','// Removed inherited navigation')))


@lru_cache(maxsize=1)
def benchmark():
    # Link the two pages beside the extracted Benchmark view from this checkout.
    extras = [SRC/'ui/benchmark_cpu_page.cpp', SRC/'ui/memory_benchmark_view.cpp',
              SRC/'mining/memory_benchmark_search.cpp']
    return probe('benchmark-view.cpp', benchmark_source(), extras, ('correct', 'wrong'))


@lru_cache(maxsize=1)
def atlas():
    return probe('atlas-framing.cpp', (HERE/'incident_atlas_framing.cpp').read_text(encoding='utf-8'),
                 modes=('after', 'before', 'manual'))


def name_source():
    main = (SRC/'app/main.cpp').read_text(encoding='utf-8')
    return ((HERE/'incident_public_views.cpp').read_text(encoding='utf-8')
            .replace('/* DISPLAY */',part(main,'if(*socialBinding==wanted&&*socialConnection)', 'if(*socialPreparing)return;'))
            .replace('/* LABEL */',part(main,'(*displayConnection)->nameShown=[]', '// Just before a first name'))
            .replace('/* NAMES */',part(main,'social->setLeaderboardNameReader([displayConnection,', 'social->setLeaderboardCacheScope(')))


@lru_cache(maxsize=1)
def names():
    return probe('public-views.cpp',name_source(),social_view_inputs(),
                 ('current','replaced'))
