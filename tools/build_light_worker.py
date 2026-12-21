"""Build the shared Light Miner and Gold gateway worker from this checkout."""

import argparse
import os
from pathlib import Path
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dependencies", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--secp256k1", type=Path,
                        help="libsecp256k1 built from the Core's src/secp256k1 (libsecp256k1-6.dll, libsecp256k1.so.6)")
    args = parser.parse_args()

    source = Path(__file__).resolve().parents[1] / "src"
    engine = source / "engine"
    dependencies = args.dependencies.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True)
    command = [
        sys.executable, "-m", "PyInstaller", "--name", "pgn-light-worker",
        "--onedir", "--noupx", "--specpath", str(output / "spec"),
        "--workpath", str(output / "work"), "--distpath", str(output / "dist"),
    ]
    for path in (
        engine / "runtime_host", source / "protocol",
        engine / "cpu_auditor" / "shared_service", engine / "shared_composite",
    ):
        command.extend(("--paths", str(path)))
    if args.secp256k1 is not None:
        # The witness curve loads it from beside its modules: BIP340 checks about 45 times faster (21 Dec 2026).
        command.extend(("--add-binary", f"{args.secp256k1.resolve(strict=True)}{os.pathsep}."))
    command.append(str(engine / "gold" / "desktop_light_worker.py"))
    env = dict(os.environ, PYTHONPATH=str(dependencies), PYTHONNOUSERSITE="1")
    subprocess.run(command, env=env, check=True)

    name = "pgn-light-worker.exe" if os.name == "nt" else "pgn-light-worker"
    worker = output / "dist" / "pgn-light-worker" / name
    subprocess.run([str(worker), "--help"], check=True)
    subprocess.run([str(worker), "--serve-gold", "--help"], check=True)
    subprocess.run([str(worker), "--serve-light", "--help"], check=True)


if __name__ == "__main__":
    main()
