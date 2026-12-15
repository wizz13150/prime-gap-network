"""Node executes actual renderer functions in isolation, no browser or network."""
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / 'assets/audit3d'
SCENE = ASSETS / 'audit_network_scene.mjs'
LINUX = ROOT / 'src/ui/audit3d/audit_linux_surface.h'


def code(path, start, end):
    text = path.read_text('utf-8-sig')
    a = text.index(start)
    return text[a:text.index(end, a + len(start))]


def run_scene(script):
    child = subprocess.run(
        ['node', '--v8-pool-size=1', '-'], input=script, text=True, encoding='utf-8',
        capture_output=True, timeout=20)
    if child.returncode:
        raise RuntimeError(child.stderr[:1200])
    return json.loads(child.stdout)
