"""Apply the two scoped module replacements to the exact public Ubuntu worker."""

import argparse
import json
from pathlib import Path
from struct import Struct, pack_into
from subprocess import run
import sys
from time import monotonic, sleep


HERE = Path(__file__).resolve().parent
REPRISE = HERE.parents[1]
PUBLIC_SHA = "03d98e6cb21a2f3cc28adbba73e62d21603ee870df65dfd4959b6b8eb83f51b9"
SOURCES = {
    "compact_audit_worker": (HERE / "compact_audit_worker.py",
                             "0d2883338ce3dc1bf7c7a4ef55256357653f2128464b6e83dae42186a9451b63"),
    "gold_gateway_server": (REPRISE / "p73/native-full-node/src/engine/gold/gold_gateway_server.py",
                            "016c0efbecc2bfdc1dfef9b391509e9edd6f2d794548d6997688e808e7afea91"),
}
ELF = Struct("<16sHHIQQQIHHHHHH")
SECTION = Struct("<IIQQQQIIQQ")


def archive_helpers():
    source = HERE / "windows-graft-v3/repack.py"
    module = source.read_text(encoding="utf-8")
    assert module.count("version == 314") == 1
    scope = {"__name__": "ubuntu_archive_writer", "__file__": str(source)}
    exec(compile(module.replace("version == 314", "version == 312"), str(source), "exec"), scope)
    scope["SOURCES"] = SOURCES
    return scope


def layout(image):
    ident, _, _, _, _, _, section_offset, _, _, _, _, size, count, string_index = ELF.unpack_from(image)
    assert ident[:6] == b"\x7fELF\x02\x01" and size == SECTION.size and string_index == count - 1
    table = [list(SECTION.unpack_from(image, section_offset + i * size)) for i in range(count)]
    string_start, string_size = table[string_index][4:6]
    strings = image[string_start:string_start + string_size]
    names = [strings[entry[0]:].split(b"\x00", 1)[0].decode() for entry in table]
    archive_index = names.index("pydata")
    assert names[string_index] == ".shstrtab"
    start, length = table[archive_index][4:6]
    stop = start + length
    assert 0 < start < stop == string_start and section_offset + count * size == len(image)
    assert not any(image[string_start + string_size:section_offset])
    assert table[archive_index][2] == table[string_index][2] == 0
    return start, stop, table, archive_index, string_index, strings


def repackage(original, helpers):
    start, stop, table, archive_index, string_index, strings = layout(original)
    candidate, modules = helpers["rebuild"](original[:stop])
    assert candidate[:start] == original[:start]
    table[archive_index][5] = len(candidate) - start
    table[string_index][4] = len(candidate)
    section_offset = (len(candidate) + len(strings) + 7) & ~7
    prefix = bytearray(candidate[:start])
    pack_into("<Q", prefix, 40, section_offset)
    padding = bytes(section_offset - len(candidate) - len(strings))
    output = bytes(prefix) + candidate[start:] + strings + padding + b"".join(SECTION.pack(*entry) for entry in table)
    assert layout(output) == (start, len(candidate), table, archive_index, string_index, strings)
    assert output[:40] == original[:40] and output[48:start] == original[48:start]
    return output, modules, start


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path)
    parser.add_argument("--directory", type=Path, default=Path("/dev/shm/pgn-189-ubuntu-public29-graft"))
    parser.add_argument("--hold-seconds", type=int, default=300)
    args = parser.parse_args()
    assert not sys.flags.optimize and sys.version_info[:2] == (3, 12)
    assert args.directory.resolve().is_relative_to(Path("/dev/shm")) and 0 <= args.hold_seconds <= 600
    sys.path.insert(0, str(REPRISE / "p71/linux-deps"))
    from PyInstaller.archive.readers import CArchiveReader

    helpers = archive_helpers()
    digest = helpers["digest"]
    assert args.base.stat().st_size < 5_000_000
    original = args.base.read_bytes()
    assert digest(original) == PUBLIC_SHA
    payload, modules, start = repackage(original, helpers)
    assert len(payload) < 5_000_000
    args.directory.mkdir()
    executable = args.directory / "pgn-light-worker"
    with executable.open("xb") as file:
        file.write(payload)
    executable.chmod(0o755)
    verification = helpers["verify"](args.base, executable, modules, CArchiveReader)
    verification["readelf"] = not run(["readelf", "-h", "-SW", "-lW", str(executable)], capture_output=True,
                                      check=True).stderr
    assert verification["readelf"]
    receipt = dict(request="PGN-REPRISE-20261130-189", private=True, runtime_executed=False, platform="linux-x86_64",
                   original=str(args.base), original_sha256=PUBLIC_SHA, original_bytes=len(original),
                   candidate=str(executable), candidate_sha256=digest(executable.read_bytes()), candidate_bytes=len(payload),
                   elf_prefix_excluding_section_table_location_sha256=digest(original[:40] + original[48:start]),
                   modules=modules, verification=verification)
    with (HERE / "ubuntu-graft-public29-receipt.json").open("x", encoding="utf-8") as file:
        json.dump(receipt, file, indent=2)
        file.write("\n")
    print(json.dumps({"path": str(executable), "sha256": receipt["candidate_sha256"], **verification}), flush=True)
    deadline = monotonic() + args.hold_seconds
    while monotonic() < deadline:
        sleep(min(30, max(0, deadline - monotonic())))


if __name__ == "__main__":
    main()
