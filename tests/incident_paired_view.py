"""R19. Drive the real paired desk and card with two in-memory event orders."""
from functools import lru_cache
import json
import os
from pathlib import Path
import subprocess
import tempfile

import incident_native as native

HERE = Path(__file__).parent.resolve()
SRC = native.ROOT / 'src'


def source():
    main = (SRC / 'app/main.cpp').read_text(encoding='utf-8')
    def part(first, stop):
        start = main.index(first)
        return main[start:main.index(stop, start)]
    packet = part('static QJsonObject miningViewPacket(', 'static void observeMiningGaps(')
    # Bind the packet producer to the paired feed's signal double.
    packet = packet.replace('const pgn::app::HorizonLightWorker& worker', 'const auto& worker')
    return ((HERE / 'incident_paired_view.cpp').read_text(encoding='utf-8')
            .replace('/* PACKET */', packet)
            .replace('/* GAPS */', part('static void observeMiningGaps(', 'struct HorizonRestart'))
            .replace('/* DESK */', part('auto* lightMining=new pgn::ui::HorizonLightMiningPresentation',
                                       '   using Presentation=pgn::ui::HorizonLightMiningPresentation;'))
            .replace('/* INVENTORY */', part('auto sample=pgn::engine::localHardwareSnapshot(value);',
                                              'auto environment=pgn::app::lightLaunchEnvironment('))
            .replace('/* MATCH */', part('const auto match=std::find_if(sample->devices.cbegin()',
                                         '\n     });\n   };\n   QObject::connect(hardwareTimer,')))


@lru_cache(maxsize=1)
def readings():
    # Build the canvas itself. The same support libraries as the existing Qt
    # sampler regression are linked, but neither a sampler nor a worker runs.
    build = Path(os.getenv('PGN_CMAKE_BUILD', native.ROOT.parent/'build-rr')).resolve()
    components = ('mining-ui wallet-runtime mining-model catalog-projection source-history '
                  'booking scientific-archive verification-journal-reader exact-rpc-money')
    libraries = [build / ('libpgn-' + n + '.a') for n in components.split()]
    extra = [SRC/'ui/mining_canvas.cpp', '-Wl,--start-group', *libraries, '-Wl,--end-group',
             '-L'+str(native.qt_prefix()/'lib'), '-lQt6Concurrent', '-lsqlite3', '-lz']
    if os.name == 'nt':
        extra += '-ld3d11 -ldxgi -ldxguid -ld3d12 -lws2_32 -lmpr -luserenv'.split()
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp).resolve()
        src = folder / 'paired-view.cpp'
        src.write_text(source(), encoding='utf-8')
        exe, env = native.build(src, folder, extra=extra)
        env.update(HOME=str(folder), USERPROFILE=str(folder), APPDATA=str(folder),
                   LOCALAPPDATA=str(folder), XDG_CONFIG_HOME=str(folder), XDG_DATA_HOME=str(folder),
                   XDG_CACHE_HOME=str(folder), PGN_HORIZON_HOME=str(folder))
        return json.loads(subprocess.check_output([exe], cwd=folder, env=env, timeout=30))


if __name__ == '__main__':
    print(json.dumps(readings(), indent=2, ensure_ascii=False))
