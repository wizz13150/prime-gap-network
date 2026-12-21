"""Build libsecp256k1 from the Core's own sources (wallet/.../src/secp256k1) as a shared library for this platform.

The witness curve (src/engine/gold/witness_curve.py) loads it from beside the engine; build_light_worker.py takes it
with --secp256k1. One translation unit, as the known Python bindings build it; Windows with MSVC (vcvars64.bat),
Linux with gcc. The result is checked at once against the plain Python curve (tests/test_courbe_native.py).
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "wallet" / "riecoin-core-upstream-v2606" / "src" / "secp256k1"
UNITS = ("src/secp256k1.c", "src/precomputed_ecmult.c", "src/precomputed_ecmult_gen.c")
DEFINES = ("SECP256K1_BUILD", "ENABLE_MODULE_EXTRAKEYS=1", "ENABLE_MODULE_SCHNORRSIG=1")
VCVARS = Path(r"C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat")


def build(output):
    output.mkdir(parents=True, exist_ok=True)
    units = [str(SOURCE / unit) for unit in UNITS]
    if os.name == "nt":
        library = output / "libsecp256k1-6.dll"
        flags = " ".join(f"/D{d}" for d in DEFINES + ("SECP256K1_DLL_EXPORT",))
        # A command file: cmd reads its quotes as written (subprocess would escape them as \\").
        script = output / "build-secp256k1.cmd"
        script.write_text(f'@call "{VCVARS}" >nul\r\n@cl /nologo /O2 /LD /MD {flags} /I"{SOURCE / "include"}" '
                          f'/I"{SOURCE / "src"}" ' + " ".join(f'"{u}"' for u in units) + f' /Fe:"{library}"\r\n',
                          encoding="ascii")
        subprocess.run(["cmd", "/c", str(script)], check=True, cwd=output)
    else:
        library = output / "libsecp256k1.so.6"
        subprocess.run(["gcc", "-O2", "-fPIC", "-shared", "-fvisibility=hidden", *(f"-D{d}" for d in DEFINES),
                        f"-I{SOURCE / 'include'}", f"-I{SOURCE / 'src'}", *units, "-Wl,-soname,libsecp256k1.so.6",
                        "-o", str(library)], check=True)
    return library


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    library = build(args.output.resolve())
    env = dict(os.environ, PGN_SECP256K1=str(library), PGN_SECP256K1_REQUIRED="1")
    subprocess.run([sys.executable, "-m", "unittest", "tests.test_courbe_native"], check=True, cwd=ROOT, env=env)
    print(library)


if __name__ == "__main__":
    main()
