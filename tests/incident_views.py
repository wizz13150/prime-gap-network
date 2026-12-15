"""Share only a completed probe within one run. Sources and executables stay local."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import incident_native as native


def probe(name):
    cache = os.getenv("PGN_TEST_CACHE")
    data = Path(cache)/(name+".json") if cache else None
    if data and data.exists():
        return json.loads(data.read_text())
    with tempfile.TemporaryDirectory() as d:
        folder=Path(d)
        args=native.loopback_fixture(folder) if name=="incident_page" else []
        extra=[] if args else [native.ROOT/'src/booking/decimal_range.cpp',
                              native.ROOT/'src/ui/scientific_coverage_presentation.cpp']
        binary,env=native.build(native.TESTS/(name+".cpp"),folder,extra)
        raw=subprocess.check_output([binary,*args],cwd=d,env=env,timeout=140)
        result=json.loads(raw.splitlines()[-1])
        if data:
            part=data.with_suffix('.'+str(os.getpid())+".tmp")
            part.write_text(json.dumps(result))
            part.replace(data)
        return result
