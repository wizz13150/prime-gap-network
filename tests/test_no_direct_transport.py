"""Check Horizon and EngineRuntime for the retired direct transport without running them."""

import argparse
import io
import mmap
import os
from pathlib import Path
import re
import stat
import struct
import sys
import tempfile
import zipfile
import zlib


RULES = {
    "SSH/SCP command": (
        rb'''(?<![\w.-])(?:ssh|scp)\.exe(?![\w.-])'''
        rb'''|(?:^|[\x00"'`])(?:ssh|scp)(?=$|[\x00"'` \t])'''
        rb'''|[/\\](?:ssh|scp)(?=$|[\x00"'`\r\n])'''
        rb'''|(?:/[a-z0-9._~+@-]+)+/(?:ssh|scp)(?=[ \t])'''
        rb'''|(?:^|[\r\n;|&])[ \t]*(?:ssh|scp)[ \t]+-'''
        rb'''|[\x5a\x7a\xda\xfa]\x03(?:ssh|scp)'''
    ),
    "SSH command or library": rb"(?<![\w.-])(?:sftp\.exe|ssh-keyscan|ssh-keygen|ssh-agent|plink\.exe|pscp\.exe|openssh|libssh2?)(?![\w.-])|(?<!\w)(?:paramiko[.\\/]|ssh://)",
    "SSH endpoint configuration": rb"(?<!\w)(?:strict[-_]?host[-_]?key[-_]?checking|host[-_]?key[-_]?alias|(?:user|global)[-_]?known[-_]?hosts[-_]?file|known_hosts|identitiesonly|ssh[-_]?identityfile|identityfile(?=[ \t]*=|[ \t]+[.~\\/])|ssh_config|sshd_config|ssh[-_]?(?:host|user|port|key|program|executable)|hardware_endpoint)(?!\w)",
    "direct transport protocol": (
        rb"(?<![\w-])(?:pgn-native-host-transport-2|pgn-existing-host-transport-recovery-1|"
        rb"pgn-ssh-observation-trace-1|pgn-paired-transport(?:\.exe)?|execution-host\.json|horizon[_-]c3[_-]executor|"
        rb"ssh[_-]snapshot[_-]transport|wizz-paired-transport|PGN_HORIZON_C3_TRANSPORT(?:_SHA256)?|"
        rb"PGN_REMOTE_(?:DISPLAY|ACCESS)_SIGNED_1|remote_gpu_lease_file|pgn-vanity-worker-1|"
        rb"--worker-state|--cancel-worker)(?![\w-])"
    ),
}
MARKER = re.compile(b"|".join(b"(?P<R%d>" % i + value + b")"
                            for i, value in enumerate(RULES.values())), re.IGNORECASE | re.MULTILINE)
RULE_NAMES = tuple(RULES)
ANCHOR = re.compile(rb"ssh|scp|sftp|plink|pscp|paramiko|strict[-_]?host|host[-_]?key|known[-_]?hosts|identitiesonly|identityfile|"
                    rb"hardware_endpoint|pgn-native-host-transport|pgn-existing-host-transport-recovery|"
                    rb"pgn-paired-transport|execution-host\.json|horizon[_-]c3|wizz-paired-transport|pgn_remote_|remote_gpu_lease_file|"
                    rb"pgn-vanity-worker-1|--worker-state|--cancel-worker",
                    re.IGNORECASE)
WIDE_LE = re.compile(rb"(?:[ -~]\x00){3,}")
WIDE_BE = re.compile(rb"(?:\x00[ -~]){3,}")
OPENSSL_LIBRARY = re.compile(r"(?:^|[/\\!])libcrypto(?:-[\w-]+)?(?:\.dll|\.so(?:\.\d+)*)$", re.IGNORECASE)
OPENSSL_OIDS = re.compile(rb"secureShell(?:Client\x00{1,32}SSH Client|Server\x00{1,32}SSH Server)\x00")
SOURCE_EXT = {".bat", ".c", ".cc", ".cmd", ".cpp", ".cu", ".cuh", ".h", ".hpp", ".inc", ".mm",
              ".cmake", ".json", ".js", ".mjs", ".ps1", ".py", ".qml", ".rs", ".sh", ".toml", ".ui"}
COOKIE_MAGIC = b"MEI\x0c\x0b\x0a\x0b\x0e"
COOKIE = struct.Struct("!8sIIII64s")
TOC_ENTRY = struct.Struct("!iIIIBc")
COFF_HEADER = struct.Struct("<HHIIIHH")
COFF_SYMBOL_SIZE = 18
PE_SECTION_SIZE = 40
MAX_MEMBER = 256 * 1024 * 1024
MAX_EXPANDED = 2 * 1024 * 1024 * 1024
MAX_NESTING = 6


class Scanner:
    def __init__(self):
        self.findings = set()
        self.files = 0
        self.expanded = 0

    def markers(self, data, label):
        if not ANCHOR.search(data):
            return
        openssl = bool(OPENSSL_LIBRARY.search(label))
        for match in MARKER.finditer(data):
            name = RULE_NAMES[int(match.lastgroup[1:])]
            if openssl and name == "SSH/SCP command" and match.group() == b"\x00SSH":
                # OpenSSL TLS certificate tables carry two SSH OID display labels.
                context = data[max(0, match.start() - 64):match.end() + 8]
                if OPENSSL_OIDS.search(context):
                    continue
            self.findings.add((label, name))

    def expanded_bytes(self, size):
        self.expanded += size
        if size > MAX_MEMBER or self.expanded > MAX_EXPANDED:
            raise ValueError("archive expansion limit exceeded")

    def data(self, data, label, depth=0, zip_source=None):
        if depth > MAX_NESTING:
            raise ValueError("archive nesting limit exceeded")
        if label.lower().endswith((".zip", ".whl")) or data[:4] in (b"PK\x03\x04", b"PK\x05\x06"):
            with zipfile.ZipFile(zip_source if zip_source is not None else io.BytesIO(data)) as archive:
                for entry in archive.infolist():
                    member = f"{label}!{entry.filename}"
                    self.markers(entry.filename.encode("utf-8"), member)
                    if not entry.is_dir():
                        self.expanded_bytes(entry.file_size)
                        self.data(archive.read(entry), member, depth + 1)
            return
        if not self.pe_strings(data, label):
            self.scan_strings(data, label)
        if data[:4] == b"PYZ\0":
            self.pyz(data, label, depth)
        elif data[:2] == b"MZ" or data[:4] == b"\x7fELF":
            self.carchive(data, label, depth)

    def scan_strings(self, data, label):
        self.markers(data, label)
        for wide in (WIDE_LE, WIDE_BE):
            for match in wide.finditer(data):
                self.markers(match.group().replace(b"\x00", b""), label)

    def pe_strings(self, data, label):
        if data[:2] != b"MZ" or len(data) < 64:
            return False
        pe = struct.unpack_from("<I", data, 60)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            return False
        _, sections, _, symbols, count, optional, _ = COFF_HEADER.unpack_from(data, pe + 4)
        if not symbols or not count:
            return False
        section_table = pe + 4 + COFF_HEADER.size + optional
        names = symbols + count * COFF_SYMBOL_SIZE
        if not section_table + sections * PE_SECTION_SIZE <= symbols < names <= len(data) - 4:
            raise ValueError("invalid PE COFF symbol table range")
        for section in range(sections):
            size, start = struct.unpack_from("<II", data, section_table + section * PE_SECTION_SIZE + 16)
            if size and start + size > symbols:
                raise ValueError("PE symbol table overlaps a file-backed section")
        name_size = struct.unpack_from("<I", data, names)[0]
        if not 4 <= name_size <= len(data) - names:
            raise ValueError("invalid PE COFF string table range")

        with memoryview(data)[:symbols] as image:
            self.scan_strings(image, label)
        with memoryview(data)[names + 4:] as strings:
            self.scan_strings(strings, label)
        # A long name is stored in the string table above. Its numeric offset
        # and the address and auxiliary fields of the record are not strings.
        pos = symbols
        while pos < names:
            short_name = data[pos:pos + 8]
            if short_name[:4] != b"\0" * 4:
                self.markers(short_name.split(b"\0", 1)[0], label)
            pos += COFF_SYMBOL_SIZE * (1 + data[pos + COFF_SYMBOL_SIZE - 1])
        if pos != names:
            raise ValueError("invalid PE COFF auxiliary record range")
        return True

    def carchive(self, data, label, depth):
        # PyInstaller CArchive cookie and table contain lengths, offsets and names.
        footer = data.rfind(COOKIE_MAGIC)
        if footer < 0:
            return
        _, length, toc_offset, toc_length, _, _ = COOKIE.unpack_from(data, footer)
        body = footer + COOKIE.size - length
        pos = body + toc_offset
        end = pos + toc_length
        if not (0 <= body <= pos <= end <= footer):
            raise ValueError("invalid PyInstaller table range")
        while pos < end:
            size, offset, packed, unpacked, compressed, typecode = TOC_ENTRY.unpack_from(data, pos)
            if size < TOC_ENTRY.size or pos + size > end or body + offset + packed > body + toc_offset:
                raise ValueError("invalid PyInstaller member range")
            name = data[pos + TOC_ENTRY.size:pos + size].partition(b"\0")[0]
            member = f"{label}!{name.decode('utf-8', 'replace')}"
            self.markers(name, member)
            if typecode in (b"d", b"o"):
                pos += size
                continue  # External dependency or bootloader option.
            self.expanded_bytes(unpacked)
            if compressed not in (0, 1) or packed > MAX_MEMBER:
                raise ValueError("invalid PyInstaller compression metadata")
            entry = data[body + offset:body + offset + packed]
            if compressed:
                inflater = zlib.decompressobj()
                entry = inflater.decompress(entry, unpacked + 1)
                if not inflater.eof or inflater.unused_data:
                    raise ValueError("invalid PyInstaller compressed stream")
            if len(entry) != unpacked:
                raise ValueError("PyInstaller member size mismatch")
            self.data(entry, member, depth + 1)
            pos += size

    def pyz(self, data, label, depth):
        # PYZ stores consecutive zlib streams before its marshalled TOC. Scan
        # payloads without loading the marshalled data into the interpreter.
        toc = struct.unpack_from("!I", data, 8)[0]
        if not 12 <= toc <= len(data):
            raise ValueError("invalid PyInstaller PYZ table offset")
        pos = 12
        while pos < min(toc, 17) and data[pos] == 0:
            pos += 1
        index = 0
        while pos < toc:
            inflater = zlib.decompressobj()
            entry = bytearray()
            while pos < toc and not inflater.eof:
                chunk = data[pos:min(pos + 65536, toc)]
                entry.extend(inflater.decompress(chunk, MAX_MEMBER + 1 - len(entry)))
                if len(entry) > MAX_MEMBER or inflater.unconsumed_tail:
                    raise ValueError("PyInstaller PYZ member too large")
                pos += len(chunk) - len(inflater.unused_data)
            if not inflater.eof:
                raise ValueError("incomplete PyInstaller PYZ member")
            self.expanded_bytes(len(entry))
            self.data(entry, f"{label}!PYZ member {index}", depth + 1)
            index += 1

    def file(self, path):
        self.markers(path.name.encode("utf-8"), str(path))
        with path.open("rb") as stream:
            if path.stat().st_size:
                with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                    self.data(data, str(path), zip_source=path)
            elif path.suffix.casefold() in (".zip", ".whl", ".exe"):
                raise ValueError(f"empty artifact: {path}")
        self.files += 1

    def tree(self, root, source=False):
        def walk_error(error):
            raise error

        start = root / "src" if source else root
        if not start.is_dir():
            raise ValueError(f"missing source directory: {start}")
        cmake = root / "CMakeLists.txt"
        if source and cmake.is_file():
            self.file(cmake)
        count = self.files
        for directory, subdirs, files in os.walk(start, onerror=walk_error):
            directory = Path(directory)
            if source:
                subdirs[:] = [name for name in subdirs if name not in {"vendor", "third_party", "__pycache__"}]
            for name in subdirs:
                path = directory / name
                attrs = getattr(path.lstat(), "st_file_attributes", 0)
                if path.is_symlink() or attrs & stat.FILE_ATTRIBUTE_REPARSE_POINT:
                    raise ValueError(f"linked directory in scan input: {path}")
                self.markers(name.encode("utf-8"), str(path))
            for name in sorted(files):
                path = directory / name
                if source and path.suffix.casefold() not in SOURCE_EXT and name != "CMakeLists.txt":
                    continue
                if path.is_symlink() and (source or not path.resolve(strict=True).is_relative_to(start.resolve())):
                    raise ValueError(f"linked file outside scan scope: {path}")
                self.file(path)
        if self.files == count:
            raise ValueError(f"no files to scan: {start}")


def self_test():
    def pe_with_symbol(name):
        header = bytearray(88)
        header[:2] = b"MZ"
        struct.pack_into("<I", header, 60, 64)
        header[64:68] = b"PE\0\0"
        COFF_HEADER.pack_into(header, 68, 0x8664, 0, 0, len(header), 1, 0, 0)
        return header + struct.pack("<8sIhHBBI", name, 0x00485373, 1, 0, 2, 0, 4)

    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        source = root / "src"
        source.mkdir()
        source_file = source / "launch.cpp"
        source_file.write_bytes(b'auto program = "ssh"; auto option = "IdentitiesOnly=yes";')
        path_file = source / "launch.sh"
        path_file.write_bytes(b"/usr/bin/ssh worker.example command")
        old_profile = source / "paired.json"
        old_profile.write_bytes(b'{"PGN_HORIZON_C3_TRANSPORT_SHA256":"fixture"}')
        old_descriptor = source / "execution-host.json"
        old_descriptor.write_bytes(b"{}")
        (source / "local_profile.cpp").write_bytes(b'auto archived = "worker-stream.json";')
        horizon = root / "Horizon.exe"
        horizon.write_bytes(b"MZ\x01" + "StrictHostKeyChecking=yes".encode("utf-16le"))
        bundle = root / "EngineRuntime.zip"
        nested = io.BytesIO()
        with zipfile.ZipFile(nested, "w", zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("engine.conf", 'schema = "pgn-native-host-transport-2"')
            archive.writestr("bin/scp.exe", b"MZfixture")
        module = zlib.compress(b'"pgn-paired-transport.exe"\xda\x03ssh')
        pyz = b"PYZ\0\0\0\0\0" + struct.pack("!I", 17 + len(module)) + b"\0" * 5 + module
        packed = zlib.compress(pyz)
        entry = TOC_ENTRY.pack(26, 0, len(packed), len(pyz), 1, b"z") + b"code.pyz"
        footer = COOKIE.pack(COOKIE_MAGIC, len(packed) + len(entry) + COOKIE.size,
                             len(packed), len(entry), 312, b"python312.dll")
        with zipfile.ZipFile(bundle, "w", zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("embedded.zip", nested.getvalue())
            archive.writestr("engine.exe", b"MZfixture" + packed + entry + footer)
        scanner = Scanner()
        scanner.tree(root, source=True)
        scanner.file(horizon)
        scanner.file(bundle)
        expected = {
            (str(source_file), "SSH/SCP command"),
            (str(source_file), "SSH endpoint configuration"),
            (str(path_file), "SSH/SCP command"),
            (str(old_profile), "direct transport protocol"),
            (str(old_descriptor), "direct transport protocol"),
            (str(horizon), "SSH endpoint configuration"),
            (f"{bundle}!embedded.zip!engine.conf", "direct transport protocol"),
            (f"{bundle}!embedded.zip!bin/scp.exe", "SSH/SCP command"),
            (f"{bundle}!engine.exe!code.pyz!PYZ member 0", "direct transport protocol"),
            (f"{bundle}!engine.exe!code.pyz!PYZ member 0", "SSH/SCP command"),
        }
        if scanner.findings != expected:
            raise ValueError(f"fixture findings differ: {scanner.findings ^ expected}")
        clean = Scanner()
        clean.data(b'{"host":"127.0.0.1","user":"alice","url":"https://pgn.example",'
                   b'"schema":"PGN_NETWORK_V1","profile":"cpu-controllers.json"}', "network")
        clean.data("worker-stream.json".encode("utf-16le"), "worker compatibility")
        clean.data(b"# CPU/SSH deployments and workspaces stay intact.\n", "historical prose")
        clean.data(b"MZfixture\0secureShellClient\0\0SSH Client\0secureShellServer\0SSH Server\0",
                   "EngineRuntime/libcrypto-3.dll")
        clean.data(pe_with_symbol(b"func"), "EngineRuntime/clean.exe")
        if clean.findings:
            raise ValueError(f"PGN network fixture rejected: {clean.findings}")
        clean.data(b"MZfixture\0secureShellServer\0SSH Server\0ssh -o BatchMode=yes\0",
                   "EngineRuntime/libcrypto-3.dll")
        clean.data(pe_with_symbol(b"ssh"), "EngineRuntime/symbol.exe")
        if clean.findings != {("EngineRuntime/libcrypto-3.dll", "SSH/SCP command"),
                              ("EngineRuntime/symbol.exe", "SSH/SCP command")}:
            raise ValueError("command in a shared library or a symbol name went undetected")
    print("Self-test passed: source, archive filename, UTF-16, nested ZIP and PyInstaller")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--horizon", type=Path, help="built Horizon executable")
    parser.add_argument("--engine-runtime", type=Path, action="append", default=[],
                        help="actual EngineRuntime directory or ZIP bundle; may repeat")
    parser.add_argument("--source-root", type=Path, help="repository containing the authored src tree")
    parser.add_argument("--self-test", action="store_true", help="exercise synthetic positive and negative fixtures")
    options = parser.parse_args(argv)
    if not any((options.horizon, options.engine_runtime, options.source_root, options.self_test)):
        parser.error("supply a Horizon binary, EngineRuntime, source tree, or --self-test")
    scanner = Scanner()
    try:
        if options.self_test:
            self_test()
        if options.source_root:
            scanner.tree(options.source_root, source=True)
        if options.horizon:
            scanner.file(options.horizon)
        for runtime in options.engine_runtime:
            if runtime.is_dir():
                scanner.tree(runtime)
            else:
                scanner.file(runtime)
    except (OSError, RuntimeError, ValueError, struct.error, zipfile.BadZipFile, zlib.error) as error:
        print(f"Scan failed: {error}", file=sys.stderr)
        return 2
    for label, reason in sorted(scanner.findings):
        print(f"{label}: {reason}", file=sys.stderr)
    if scanner.findings:
        return 1
    if scanner.files:
        print(f"Direct transport check passed for {scanner.files} files")
    return 0


if __name__ == "__main__":
    sys.exit(main())
