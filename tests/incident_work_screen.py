"""APV/R16. Run the real work reader, table, Qt rail and embedded marker model offline."""
from functools import lru_cache
import json
from pathlib import Path
import subprocess
import tempfile

import incident_native as native

HERE = Path(__file__).parent.resolve()
SRC = native.ROOT / 'src'


def _part(text, first, stop):
    start = text.index(first)
    return text[start:text.index(stop, start)]


def source():
    main = (SRC / 'app/main.cpp').read_text(encoding='utf-8')
    status = (SRC / 'app/horizon_light_status.h').read_text(encoding='utf-8')
    fixture = (native.TESTS / 'gateway_identity_test.cpp').read_text(encoding='utf-8')
    return ((HERE / 'incident_work_screen.cpp').read_text(encoding='utf-8')
            .replace('/* PUBLIC CERT */', _part(fixture, 'constexpr char TestCertificate[]', 'QList<QSslError> refuse'))
            .replace('/* SELF SIGNED */', _part(status, 'if (m_privateAuthorities)\n            connect(reply,',
                                                 'reply->setReadBufferSize(limit + 1);'))
            .replace('/* ORIGIN */', _part(main, 'const bool ownGateway=issuerFreeChain&&useLocalCore;',
                                            'const auto authoritiesOf='))
            .replace('/* READER */', _part(main, 'const auto workReader=[&inspectWallet,',
                                           'networkWork=new pgn::ui::NetworkWorkView(')))


@lru_cache(maxsize=1)
def readings():
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp).resolve()
        src = folder / 'work-screen.cpp'
        src.write_text(source(), encoding='utf-8')
        exe, env = native.build(src, folder)
        env.update(HOME=str(folder), USERPROFILE=str(folder), APPDATA=str(folder),
                   LOCALAPPDATA=str(folder), XDG_CONFIG_HOME=str(folder), XDG_DATA_HOME=str(folder),
                   XDG_CACHE_HOME=str(folder), PGN_HORIZON_HOME=str(folder))
        packet = subprocess.check_output([exe], cwd=folder, env=env, timeout=30)
        return json.loads(packet)


def embedded():
    module = native.ROOT / 'assets/audit3d/audit_activity_model.mjs'
    with tempfile.TemporaryDirectory() as tmp:
        result = subprocess.check_output(
            ['node', '--input-type=module', '-e', MARKERS, module.as_uri()],
            cwd=tmp, input=json.dumps(readings()).encode('utf-8'), timeout=20)
        return json.loads(result)


MARKERS = """
import {readFileSync} from 'node:fs';
const {auditRailMarkers} = await import(process.argv[1]);
const {atlas, activity} = JSON.parse(readFileSync(0,'utf-8'));
const palette = new Map(atlas.stage_palette.map(row=>[row.stage,row.color]));
const markers = value => auditRailMarkers(value, activity).map(
    ({request,stage})=>({request,stage,color:palette.get(stage)}));
console.log(JSON.stringify({current:markers(atlas), withoutTable:markers({...atlas,ticket_stages:[]})}));
"""
