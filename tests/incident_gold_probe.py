"""Run a tiny compiled fixture once per isolated launcher run."""
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import tempfile
import incident_native as native


def probe(name, source, headers, extra=()):
    cache = None
    if os.environ.get("PGN_TEST_CACHE"):
        # Shared only within this run. Cache numbers, never executables or exceptions.
        digest = sha256(source.encode())
        for path in (*headers, *extra):
            digest.update(path.read_bytes())
        cache = Path(os.environ["PGN_TEST_CACHE"]) / f"{name}-{digest.hexdigest()}.txt"
    if cache and cache.is_file():
        output = cache.read_text(encoding="utf-8")
    else:
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work).resolve()
            src = folder / (name + ".cpp")
            src.write_text(source, encoding="utf-8")
            exe, env = native.build(src, folder, extra=extra)
            output = subprocess.check_output([exe], cwd=folder, env=env, text=True, timeout=15)
        if cache:
            cache.parent.mkdir(parents=True, exist_ok=True)
            cache.write_text(output, encoding="utf-8")
    return {key: tuple(map(int, values)) for key, *values in map(str.split, output.splitlines())}
