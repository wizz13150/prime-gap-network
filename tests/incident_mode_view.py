"""AZM1-3 and C24. Isolated Qt views, no Horizon or native services."""
from functools import lru_cache
import json
import os
from pathlib import Path
import subprocess
import tempfile

import incident_native as native

HERE = Path(__file__).parent.resolve()
SRC = native.ROOT / 'src'


def part(text, first, stop):
    start = text.index(first)
    return text[start:text.index(stop, start)]


def compile_view(name, code, modes, extra=()):
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp).resolve()
        src = folder / name
        src.write_text(code, encoding='utf-8')
        exe, env = native.build(src, folder, extra=extra, includes=[SRC/'ui'])
        result = {}
        for mode in modes:
            home = folder / mode
            home.mkdir()
            env.update({k: str(home) for k in ['HOME','USERPROFILE','APPDATA','LOCALAPPDATA',
                        'XDG_CONFIG_HOME','XDG_DATA_HOME','XDG_CACHE_HOME','PGN_HORIZON_HOME']})
            data = subprocess.check_output([exe, mode], cwd=home, env=env, timeout=30)
            result[mode] = json.loads(data)
        return result


def wallet_code():
    view = (SRC/'ui/wallet_core_view.cpp').read_text(encoding='utf-8')
    fixture = (native.TESTS/'wallet_fresh_setup_view_test.cpp').read_text(encoding='utf-8')
    setup = part(fixture, ' QTemporaryDir temp;', '\n {\n  auto* first=pgn::ui::createWalletCoreView')
    # Never enter CoreRuntime::launch. Deliver a simulated response only after
    # the real UI has attempted a launch with a saved deployment.
    if view.count('runtime_->launch();') != 1:
        raise ValueError('Recheck the Core launch boundary before running this fixture')
    return ((HERE/'incident_mode_wallet.cpp').read_text(encoding='utf-8')
            .replace('/* VIEW */', view.replace('runtime_->launch();','observeLaunch(runtime_);'))
            .replace('/* SETUP */', setup))


def wallet_linker_inputs():
    build = Path(os.getenv('PGN_CMAKE_BUILD', native.ROOT.parent/'build-rr')).resolve()
    names = ('wallet-view wallet-pages wallet-runtime exact-rpc-money catalog-projection source-history '
             'booking ssh-snapshot-transport component-update-service wallet-setup diagnostics')
    libs = [build / ('libpgn-' + name + '.a') for name in names.split()]
    extra = ['-Wl,--start-group', *libs, '-Wl,--end-group',
             '-L'+str(native.qt_prefix()/'lib'), '-lQt6Concurrent','-lz','-lsqlite3']
    if os.name == 'nt':
        extra += '-lole32 -lshlwapi -ld3d11 -ldxgi -ldxguid -ld3d12 -lws2_32 -lmpr -luserenv'.split()
    return extra


@lru_cache(maxsize=1)
def wallet():
    return compile_view('mode-wallet.cpp', wallet_code(), ['new', 'existing', 'occupied'], wallet_linker_inputs())


def roles_code():
    main = (SRC/'app/main.cpp').read_text(encoding='utf-8')
    begin = main.index('if(testnetMode', main.index('else if(goldOnlyTestnet)pgn::app::bindLightSocial('))
    slices = {
        'ATTACH': ('const auto attachAuditIdentity=[', 'pgn::ui::WalletAccountRequest protectedWallet;'),
        'DETECT': ('const auto protectedWalletSeen=', 'if(goldOnlyTestnet){\n   auto* wallet='),
        'NAME': ('const auto pairedNameWallet=[', '// A Full Node that does not mine'),
        'DISPLAY': ('if(*socialBinding==wanted&&*socialConnection)', 'if(*socialPreparing)return;'),
        'RESTART': ('struct HorizonRestart {', '\n};\n'),
        'COMMIT': ('const bool roleClose=roleTransition->pending(epoch);','if(!useLocalCore)return finish();'),
        'CAPTURE': ('captureMiningUpdate=[canvas,cpuFleet,pendingUpdateResume]', '// After every applied mining request:'),
        'SWITCH': ('[&window,&roleNotice,roleTransition,closeOwned,&captureMiningUpdate,pendingUpdateResume]', ',roleNotice,top)'),
        'RESTORE': ('try{*pendingUpdateResume=pgn::update::takeMiningUpdateResume(', 'if(resumeAfterInterruption)pgn::diagnostics::recordEvent'),
        'REQUEST': ('const auto requestLightMining=[canvas,lightWorker,device,', 'const auto localHost=QDir(root).filePath("EngineRuntime/network/'),
        'PICK': ('if(!paired&&profileGpu.isEmpty()&&environment.value("PGN_HORIZON_LIGHT_PROFILE").isEmpty()){',
                 'const auto match=std::find_if(sample->devices.cbegin()'),
        'MATCH': ('bool saved=false;\n       for(const auto& entry:*pendingUpdateResume)', 'const bool switchCrashed='),
        'ON': ('else if(saved&&!lightWorker->running())requestLightMining(true,','// The first-start wish:'),
    }
    source = (HERE / 'incident_mode_switch.cpp').read_text(encoding='utf-8')
    source = source.replace('/* STARTUP */', main[begin:main.index('if(testnetMode){\n  const auto exporter=', begin)])
    for tag, anchors in slices.items():
        fragment = part(main, *anchors)
        if tag == 'DETECT':
            presence = 'QFileInfo(keyFile).isFile()'
            if fragment.count(presence) != 1:
                raise ValueError('Recheck the mode fixture’s identity-presence boundary')
            fragment = fragment.replace(presence, 'fixtureIdentityPresent(keyFile)')
        source = source.replace('/* '+tag+' */', fragment)
    return source


@lru_cache(maxsize=1)
def roles():
    return compile_view('mode-switch.cpp', roles_code(), ['light', 'full', 'off', 'cancel'])


def ranking_code():
    main = (SRC/'app/main.cpp').read_text(encoding='utf-8')
    profiles = (native.CORE/'pgn/native_leaderboard_profiles.h').read_text(encoding='utf-8')
    return ((HERE/'incident_mode_ranking.cpp').read_text(encoding='utf-8')
            .replace('/* LINK */', part(main, 'const auto identity=service->identity();\n    const pgn::app::ProfileActivityBinding::SignNative',
                                        '\n   }\n   service->changed='))
            .replace('/* GROUP */', part(profiles, 'inline void AddProfileCounter(', '} // namespace pgn::core')))


@lru_cache(maxsize=1)
def ranking():
    build = Path(os.getenv('PGN_CMAKE_BUILD', native.ROOT.parent/'build-rr')).resolve()
    return compile_view('mode-ranking.cpp', ranking_code(), ['publish', 'peer'],
                        [SRC/'ui/social_view.cpp', build/'libpgn-social-view.a'])
