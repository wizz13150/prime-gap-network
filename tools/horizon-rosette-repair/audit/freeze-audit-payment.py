
"""Graft only the reviewed Gold publication path into exact Beta 53 workers."""
from hashlib import sha256
import json
import marshal
from pathlib import Path
import runpy
import sys
import zlib

from PyInstaller.archive.readers import CArchiveReader

ROOT = Path(__file__).resolve().parent
WORK = ROOT.parent
HELPERS = runpy.run_path(str(WORK / "route-retirement.py"))
REPACK = HELPERS["REPACK"]
MODULE = "planned_gold_settlement"
OWNER = "PlannedGoldSettlement"


def main(executable, destination):
    archive = CArchiveReader(str(executable))
    pyz = archive.open_embedded_archive(next(name for name in archive.toc if name.lower().endswith(".pyz")))
    module = pyz.extract(MODULE)
    child = HELPERS["child"]
    owner = child(module, OWNER)
    original = child(owner, "submit")
    compile_method = HELPERS["compile_method"]
    extract = HELPERS["extract"]
    baseline = compile_method(extract(ROOT / "frozen-source.py", OWNER, "submit"), original, OWNER)
    shape = HELPERS["instruction_shape"]
    assert shape(baseline) == shape(original), "Refuse to replace an unmatched Gold publication implementation"
    updated = compile_method(extract(ROOT / "frozen-candidate.py", OWNER, "submit"), original, OWNER)
    replace = HELPERS["replace_child"]
    frozen = replace(module, owner, replace(owner, original, updated))

    def replacements(*_):
        return {MODULE: zlib.compress(marshal.dumps(frozen), 6)}, {}

    originals = executable.read_bytes()
    if originals.startswith(b"\x7fELF"):
        elf = runpy.run_path(str(REPACK.parents[1] / "ubuntu-graft-repack.py"))
        helper = elf["archive_helpers"]()
        helper["rebuild"].__globals__["replacements"] = replacements
        candidate = elf["repackage"](originals, helper)[0]
    else:
        rebuild = runpy.run_path(str(REPACK))["rebuild"]
        rebuild.__globals__["replacements"] = replacements
        candidate = rebuild(originals)[0]
    with destination.open("xb") as stream:
        stream.write(candidate)
    proof = CArchiveReader(str(destination))
    revised = proof.open_embedded_archive(next(name for name in proof.toc if name.lower().endswith(".pyz")))
    assert revised.toc.keys() == pyz.toc.keys()
    for name in pyz.toc:
        assert revised.extract(name, raw=True) == (marshal.dumps(frozen) if name == MODULE else pyz.extract(name, raw=True))
    print(json.dumps({"base": sha256(originals).hexdigest(),
                      "candidate": sha256(candidate).hexdigest(),
                      "single_module_delta": MODULE}))


if __name__ == "__main__":
    main(*map(Path, sys.argv[1:]))

