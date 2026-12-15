from functools import lru_cache
import json
from pathlib import Path
import subprocess
import tempfile

import incident_native as native


@lru_cache(maxsize=1)
def observations():
    with tempfile.TemporaryDirectory() as d:
        source = Path(__file__).with_suffix('.cpp')
        exe, env = native.build(source, Path(d), [
            native.ROOT/'src/booking/decimal_range.cpp',
            native.ROOT/'src/ui/scientific_coverage_presentation.cpp'])
        return json.loads(subprocess.check_output([exe], cwd=d, env=env, timeout=30))
