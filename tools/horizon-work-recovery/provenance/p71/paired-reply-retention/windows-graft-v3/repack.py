"""Freeze two exact PGN modules on B01 and verify the resulting Windows archive."""

from hashlib import sha256
from importlib.util import MAGIC_NUMBER
import json
import marshal
import os
from pathlib import Path
from shutil import disk_usage
from struct import Struct, pack, unpack_from
import sys
from types import CodeType
import zlib


HERE = Path(__file__).resolve().parent
REPRISE = HERE.parents[2]
BASE = REPRISE / "p71/wizz-worker-10171-exact.exe"
BASE_SHA = "b01ce2e38811f8b06c0131b818f8dedbcbe2b2a2c90ce694fe87bb9b15ae7194"
SOURCES = {
    "compact_audit_worker": (HERE.parent / "compact_audit_worker.py",
                             "0d2883338ce3dc1bf7c7a4ef55256357653f2128464b6e83dae42186a9451b63"),
    "gold_gateway_server": (REPRISE / "p73/native-full-node/src/engine/gold/gold_gateway_server.py",
                            "016c0efbecc2bfdc1dfef9b391509e9edd6f2d794548d6997688e808e7afea91"),
}
COOKIE = Struct("!8sIIII64s")
ENTRY = Struct("!IIIIBc")
MAGIC = b"MEI\014\013\012\013\016"
PYZ = "PYZ.pyz"


def digest(data):
    return sha256(data).hexdigest()


def outer(data):
    cookie_at = len(data) - COOKIE.size
    magic, length, toc_offset, toc_length, version, library = COOKIE.unpack_from(data, cookie_at)
    assert magic == MAGIC and version == 314
    start = len(data) - length
    at = start + toc_offset
    assert 0 < start < at and at + toc_length == cookie_at
    entries = []
    while at < cookie_at:
        size, offset, packed, unpacked, compressed, typecode = ENTRY.unpack_from(data, at)
        name_data = data[at + ENTRY.size:at + size]
        assert size > ENTRY.size and 0 <= offset <= offset + packed <= toc_offset and b"\x00" in name_data
        name = name_data.split(b"\x00", 1)[0].decode()
        entries.append((name, offset, packed, unpacked, compressed, typecode, name_data))
        at += size
    assert at == cookie_at
    return start, toc_offset, toc_length, version, library, entries


def inner(data):
    assert data[:8] == b"PYZ\x00" + MAGIC_NUMBER
    toc_offset, = unpack_from("!I", data, 8)
    entries = marshal.loads(data[toc_offset:])
    assert isinstance(entries, list) and len(dict(entries)) == len(entries)
    return toc_offset, entries


def semantic(code):
    constants = tuple(semantic(value) if isinstance(value, CodeType) else value for value in code.co_consts)
    return (code.co_code, constants, code.co_names, code.co_varnames, code.co_cellvars, code.co_freevars, code.co_flags,
            code.co_argcount, code.co_posonlyargcount, code.co_kwonlyargcount, code.co_exceptiontable)


def functions(code):
    yield code.co_qualname, code
    for value in code.co_consts:
        if isinstance(value, CodeType):
            yield from functions(value)


def replacements(data, entries):
    result, audit = {}, {}
    for name, (path, expected) in SOURCES.items():
        source = path.read_bytes()
        assert digest(source) == expected, f"Unexpected source bytes for {name}"
        _, start, size = entries[name]
        prior_bytes = zlib.decompress(data[start:start + size])
        prior = marshal.loads(prior_bytes)
        compiled = compile(source, prior.co_filename, "exec", dont_inherit=True, optimize=0)
        if name == "gold_gateway_server":
            lines = source.splitlines(keepends=True)
            inserted, = (i for i, line in enumerate(lines) if line.startswith(b"        if (config.owned and not config.provision_owned_work"))
            assert lines[inserted + 2].startswith(b'            rpc.call("loadwallet", [config.early_audit_wallet])')
            old_source = b"".join(lines[:inserted] + lines[inserted + 3:])
            assert semantic(compile(old_source, prior.co_filename, "exec", dont_inherit=True, optimize=0)) == semantic(prior)
        else:
            old, new = dict(functions(prior)), dict(functions(compiled))
            assert not old.keys() - new.keys() and new.keys() - old.keys() == {"CompactAuditHandoff._remember_early_receipt"}
            assert {key for key, code in old.items() if semantic(code) != semantic(new[key])} == {
                "<module>", "CompactAuditHandoff", "CompactAuditHandoff._inspect", "CompactAuditHandoff._audit_candidates",
                "CompactAuditHandoff._share_early",
            }
        blob = marshal.dumps(compiled)
        result[name] = zlib.compress(blob, level=6)
        audit[name] = {"source": str(path), "source_sha256": expected,
                       "base_module_sha256": digest(prior_bytes), "module_sha256": digest(blob)}
    return result, audit


def replace_inner(data):
    toc_offset, entries = inner(data)
    replacement, audit = replacements(data, dict(entries))
    chunks = [bytearray(data[:12])]
    cursor, position = 12, 12
    updated = dict(entries)
    for name, (kind, offset, size) in sorted(entries, key=lambda member: member[1][1]):
        if not size:
            continue
        assert cursor <= offset <= offset + size <= toc_offset
        gap = data[cursor:offset]
        content = replacement.get(name, data[offset:offset + size])
        position += len(gap)
        updated[name] = kind, position, len(content)
        chunks.extend((gap, content))
        position += len(content)
        cursor = offset + size
    padding = data[cursor:toc_offset]
    chunks[0][8:12] = pack("!I", position + len(padding))
    chunks.extend((padding, marshal.dumps([(name, updated[name]) for name, _ in entries])))
    return b"".join(chunks), audit


def rebuild(data):
    start, toc_offset, toc_length, version, library, entries = outer(data)
    _, offset, packed, unpacked, compressed, typecode, _ = next(entry for entry in entries if entry[0] == PYZ)
    assert packed == unpacked and compressed == 0 and typecode == b"z"
    end = offset + packed
    pyz, modules = replace_inner(data[start + offset:start + end])
    change = len(pyz) - packed
    blocks = [data[:start + offset], pyz, data[start + end:start + toc_offset]]
    for name, at, zipped, plain, compressed, typecode, name_data in entries:
        if name == PYZ:
            zipped = plain = len(pyz)
        elif at >= end:
            at += change
        else:
            assert at + zipped <= offset
        blocks.extend((ENTRY.pack(ENTRY.size + len(name_data), at, zipped, plain, compressed, typecode), name_data))
    blocks.append(COOKIE.pack(MAGIC, len(data) - start + change, toc_offset + change, toc_length, version, library))
    return b"".join(blocks), modules


def verify(base, candidate, modules, reader):
    old, new = reader(str(base)), reader(str(candidate))
    assert list(old.toc) == list(new.toc) and old.options == new.options
    changes = {key for key in old.toc if old.extract(key) != new.extract(key)}
    assert changes == {PYZ}
    old_inner, new_inner = old.open_embedded_archive(PYZ), new.open_embedded_archive(PYZ)
    assert list(old_inner.toc) == list(new_inner.toc)
    changed = set()
    inventory = []
    for name in old_inner.toc:
        assert old_inner.toc[name][0] == new_inner.toc[name][0]
        before, after = old_inner.extract(name, raw=True), new_inner.extract(name, raw=True)
        if before != after:
            assert digest(before) == modules[name]["base_module_sha256"] and digest(after) == modules[name]["module_sha256"]
            changed.add(name)
        else:
            inventory.append((name, None if before is None else digest(before)))
    assert changed == set(SOURCES)
    raw_before, raw_after = old.extract(PYZ), new.extract(PYZ)
    entries_before, entries_after = dict(inner(raw_before)[1]), dict(inner(raw_after)[1])
    for name, _ in inventory:
        kind, first, length = entries_before[name]
        assert entries_after[name][0] == kind and entries_after[name][2] == length
        second = entries_after[name][1]
        assert raw_before[first:first + length] == raw_after[second:second + length]
    return {"verifier": "PyInstaller CArchiveReader/ZlibArchiveReader", "outer_changed": sorted(changes),
            "outer_unchanged": len(old.toc) - len(changes), "pyz_unchanged": len(inventory),
            "unchanged_pyz_inventory_sha256": digest(json.dumps(inventory, separators=(",", ":")).encode())}


def main():
    if sys.flags.optimize or sys.version_info[:2] != (3, 14):
        raise SystemExit("Use standard CPython 3.14 without optimization")
    deps = REPRISE.parents[3] / "2026-10-16/dema/work/audit71-delivery/updater-deps"
    sys.path.insert(0, str(deps))
    from PyInstaller.archive.readers import CArchiveReader

    output = HERE / "pgn-light-worker.exe"
    pending = output.with_suffix(".pending")
    receipt = HERE / "receipt.json"
    assert not any(path.exists() for path in (output, pending, receipt))
    assert BASE.stat().st_size < 5_000_000
    base = BASE.read_bytes()
    assert digest(base) == BASE_SHA
    candidate, modules = rebuild(base)
    start = outer(base)[0]
    assert start == outer(candidate)[0] and base[:start] == candidate[:start]
    assert len(candidate) < 5_000_000 and disk_usage(HERE).free - len(candidate) >= 10_000_000_000
    try:
        with pending.open("xb") as stream:
            stream.write(candidate)
            stream.flush()
            os.fsync(stream.fileno())
        check = verify(BASE, pending, modules, CArchiveReader)
        with receipt.open("x", encoding="utf-8") as file:
            json.dump(dict(request="PGN-REPRISE-20261130-189", private=True, runtime_executed=False,
                           original=str(BASE), original_sha256=BASE_SHA, original_bytes=len(base),
                           candidate=str(output), candidate_sha256=digest(candidate), candidate_bytes=len(candidate),
                           bootloader_sha256=digest(base[:start]), modules=modules, verification=check), file, indent=2)
            file.write("\n")
        pending.rename(output)
    finally:
        pending.unlink(missing_ok=True)
    print(digest(candidate), len(candidate), check)


if __name__ == "__main__":
    main()
