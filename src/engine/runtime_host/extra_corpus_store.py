"""Durable, local storage of independently verified corpus centiles."""

from collections import Counter
from contextlib import closing, contextmanager
from dataclasses import dataclass
import errno
import json
import os
from pathlib import Path
import re
import sqlite3
import stat
from uuid import uuid4

from extra_corpus_verification import meets_corpus_merit
from gap_witness import MAX_GAPS


DATABASE = "corpus-v1.sqlite3"
DATABASE_FILES = {DATABASE, DATABASE + "-wal", DATABASE + "-shm", DATABASE + "-journal"}
REPORT_FIELDS = {"start", "end", "threshold", "date", "audit_date", "miner", "auditors", "version"}
EVENT_FIELDS = {
    "ticket_number", "audit_request", "block", "height", "inclusion_block",
    "inclusion_height", "audit_date", "gold", "golds", "audits", "rosettes",
}


class CorpusDriveUnavailable(OSError):
    """The configured location is unavailable or its identity changed."""


class CorpusWriterBusy(OSError):
    """Another process owns the corpus writer lease."""


class CorpusDeletionRefused(OSError):
    """The current location cannot be matched with the confirmed corpus."""


@dataclass(frozen=True)
class ReportIdentity:
    genesis: str
    physical_request: str
    owner: str
    a2: str


@dataclass(frozen=True)
class Coverage:
    verified: frozenset[int]
    conflicts: frozenset[int]
    unavailable: frozenset[int]


def _genesis(value):
    if type(value) is not str or re.fullmatch(r"[0-9a-f]{64}", value) is None:
        raise ValueError("The complete canonical genesis hash is required")
    return value


def _file_id(info):
    # Keep full-width identifiers across all JSON consumers, including Qt.
    return [str(info.st_dev), str(info.st_ino)]


def _plain(path, directory=False, required=True):
    try:
        info = path.lstat()
    except FileNotFoundError as error:
        if not required:
            return None
        raise CorpusDriveUnavailable("Corpus drive unavailable") from error
    except OSError as error:
        raise CorpusDriveUnavailable("Corpus drive unavailable") from error
    expected = stat.S_ISDIR if directory else stat.S_ISREG
    if (not expected(info.st_mode)
            or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
            or (not directory and info.st_nlink > 1)):
        raise CorpusDriveUnavailable("Corpus drive unavailable")
    return info


def _windows_volume(path):
    import ctypes

    volume = ctypes.create_unicode_buffer(32768)
    name = ctypes.create_unicode_buffer(50)
    kernel = ctypes.windll.kernel32
    if (not kernel.GetVolumePathNameW(str(path), volume, len(volume))
            or kernel.GetDriveTypeW(volume) not in (2, 3)
            or not kernel.GetVolumeNameForVolumeMountPointW(volume, name, len(name))):
        raise CorpusDriveUnavailable("Corpus drive unavailable")
    return name.value


def _binding(root):
    if not root.is_absolute() or root == root.parent or ".." in root.parts:
        raise CorpusDriveUnavailable("Corpus drive unavailable")
    for parent in reversed(root.parents):
        _plain(parent, directory=True)
    identity = _file_id(_plain(root, directory=True))
    volume = _windows_volume(root) if os.name == "nt" else identity[0]
    return {"path": os.path.normcase(str(root)), "directory": identity, "volume": volume}


def _database_location(folder, required=True):
    _plain(folder, directory=True)
    database = _plain(folder / DATABASE, required=required)
    for name in DATABASE_FILES - {DATABASE}:
        _plain(folder / name, required=False)
    return database


@contextmanager
def _writer_lease(root, genesis):
    path = root / (".corpus-v1-" + genesis + ".lock")
    _plain(path, required=False)
    flags = os.O_RDWR | os.O_CREAT | getattr(os, "O_NOFOLLOW", 0)
    try:
        fd = os.open(path, flags, 0o600)
    except OSError as error:
        raise CorpusDriveUnavailable("Corpus drive unavailable") from error
    try:
        try:
            if os.name == "nt":
                import msvcrt

                msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
            else:
                import fcntl

                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as error:
            if error.errno in (errno.EACCES, errno.EAGAIN, errno.EDEADLK):
                raise CorpusWriterBusy("Corpus writer already active") from error
            raise
        if _file_id(os.fstat(fd)) != _file_id(_plain(path)):
            raise CorpusDriveUnavailable("Corpus drive unavailable")
        yield
    finally:
        # Closing the descriptor releases the OS lock, including after process death.
        os.close(fd)


def _json(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False)


def _fields(value, allowed):
    if type(value) is not dict or value.keys() - allowed:
        raise ValueError("Corpus metadata has unexpected fields")
    return value


def _event(value):
    _fields(value, EVENT_FIELDS)
    for item in value.get("audits", ()):
        _fields(item, {"owner", "slot", "height", "block"})
    for name in ("golds", "rosettes"):
        for item in value.get(name, ()):
            _fields(item, {"award", "lower", "gap", "block", "height", "format"})
    return value


def _pack(gaps):
    output = bytearray()
    previous = 1
    for count, (prime, gap) in enumerate(gaps):
        if (count >= MAX_GAPS or type(prime) is not int or type(gap) is not int
                or not previous < prime < 1 << 128 or not 0 < gap < 1 << 63
                or not meets_corpus_merit(prime, gap)):
            raise ValueError("Invalid ordered corpus gap list")
        output.extend(prime.to_bytes(16, "big"))
        output.extend(gap.to_bytes(8, "big"))
        previous = prime
    return bytes(output)


def _unpack(data):
    if type(data) is not bytes or len(data) % 24 or len(data) // 24 > MAX_GAPS:
        raise ValueError("Invalid corpus gap bytes")
    return tuple((int.from_bytes(data[offset:offset + 16], "big"),
                  int.from_bytes(data[offset + 16:offset + 24], "big"))
                 for offset in range(0, len(data), 24))


SCHEMA = """
    BEGIN IMMEDIATE;
    CREATE TABLE recovery_state (
        singleton INTEGER PRIMARY KEY CHECK (singleton = 1),
        genesis TEXT NOT NULL,
        corpus_id TEXT NOT NULL,
        inventory_tip TEXT
    );
    CREATE TABLE reports (
        id INTEGER PRIMARY KEY,
        physical_request TEXT NOT NULL,
        owner TEXT NOT NULL,
        a2 TEXT NOT NULL,
        metadata TEXT,
        UNIQUE (physical_request, owner, a2)
    );
    CREATE TABLE chain_links (
        sequence INTEGER PRIMARY KEY,
        report INTEGER NOT NULL REFERENCES reports(id),
        event TEXT NOT NULL
    );
    CREATE TABLE centiles (
        report INTEGER NOT NULL REFERENCES reports(id),
        centile INTEGER NOT NULL CHECK (centile BETWEEN 0 AND 99),
        gaps BLOB NOT NULL CHECK (typeof(gaps) = 'blob' AND length(gaps) % 24 = 0),
        PRIMARY KEY (report, centile)
    ) WITHOUT ROWID;
    CREATE TABLE conflicts (
        report INTEGER NOT NULL REFERENCES reports(id),
        centile INTEGER NOT NULL CHECK (centile BETWEEN 0 AND 99),
        gaps BLOB NOT NULL CHECK (typeof(gaps) = 'blob' AND length(gaps) % 24 = 0),
        PRIMARY KEY (report, centile, gaps)
    ) WITHOUT ROWID;
    PRAGMA user_version=1;
"""

REPORT_SQL = "SELECT id FROM reports WHERE physical_request=? AND owner=? AND a2=?"


def _corpus_id(db, genesis):
    if db.execute("PRAGMA user_version").fetchone() != (1,):
        raise ValueError("Unsupported corpus database schema")
    row = db.execute("SELECT genesis, corpus_id FROM recovery_state WHERE singleton=1").fetchone()
    if not row or row[0] != genesis or re.fullmatch(r"[0-9a-f]{32}", row[1]) is None:
        raise ValueError("Corpus identity differs")
    return row[1]


def _confirmation(root, genesis, db):
    folder = root / genesis
    return {
        "binding": _binding(root),
        "folder": os.path.normcase(str(folder)),
        "folder_id": _file_id(_plain(folder, directory=True)),
        "database_id": _file_id(_database_location(folder)),
        "genesis": genesis,
        "corpus_id": _corpus_id(db, genesis),
    }


def read_deletion_confirmation(root, genesis):
    """Read the selected, existing corpus identity without taking its writer lease."""
    root = Path(root)
    genesis = _genesis(genesis)
    binding = _binding(root)
    folder = root / genesis
    before = _file_id(_database_location(folder))
    with closing(sqlite3.connect((folder / DATABASE).as_uri() + "?mode=ro", uri=True, timeout=0)) as db:
        confirmation = _confirmation(root, genesis, db)
    if confirmation["binding"] != binding or confirmation["database_id"] != before:
        raise CorpusDeletionRefused("Confirmed corpus changed while reading")
    return confirmation


class CorpusStore:
    """One writer connection, bound to one configured root and complete genesis."""

    def __init__(self, root, genesis, *, expected_binding=None, create=True):
        self.root = Path(root)
        self.genesis = _genesis(genesis)
        self.folder = self.root / self.genesis
        self.path = self.folder / DATABASE
        self.binding = _binding(self.root)
        if expected_binding is not None and self.binding != expected_binding:
            raise CorpusDriveUnavailable("Corpus drive unavailable")
        self._create = create
        self._lease = None
        self._db = None

    def __enter__(self):
        if _binding(self.root) != self.binding:
            raise CorpusDriveUnavailable("Corpus drive unavailable")
        if not self._create:
            _database_location(self.folder)
        self._lease = _writer_lease(self.root, self.genesis)
        self._lease.__enter__()
        try:
            if _binding(self.root) != self.binding:
                raise CorpusDriveUnavailable("Corpus drive unavailable")
            if self._create:
                try:
                    self.folder.mkdir(exist_ok=True)
                except OSError as error:
                    raise CorpusDriveUnavailable("Corpus drive unavailable") from error
            existing = _database_location(self.folder, required=not self._create)
            mode = "rw" if existing else "rwc"
            self._db = sqlite3.connect(self.path.as_uri() + "?mode=" + mode, uri=True,
                                       timeout=0, isolation_level="IMMEDIATE")
            db = self._db
            initializing = (self._create and db.execute("PRAGMA user_version").fetchone() == (0,)
                            and not db.execute("SELECT 1 FROM sqlite_schema LIMIT 1").fetchone())
            if not initializing:
                _corpus_id(db, self.genesis)
            if db.execute("PRAGMA journal_mode=WAL").fetchone() != ("wal",):
                raise CorpusDriveUnavailable("Corpus drive unavailable")
            db.execute("PRAGMA synchronous=FULL")
            db.execute("PRAGMA foreign_keys=ON")
            if initializing:
                with db:
                    db.executescript(SCHEMA)
                    db.execute("INSERT INTO recovery_state VALUES (1, ?, ?, NULL)",
                               (self.genesis, uuid4().hex))
            self._folder_id = _file_id(_plain(self.folder, directory=True))
            self._database_id = _file_id(_database_location(self.folder))
            return self
        except BaseException:
            self.close()
            raise

    def __exit__(self, *_):
        self.close()

    def close(self):
        try:
            if self._db is not None:
                self._db.close()
                self._db = None
        finally:
            if self._lease is not None:
                self._lease.__exit__(None, None, None)
                self._lease = None

    def assert_available(self):
        if (_binding(self.root) != self.binding
                or _file_id(_plain(self.folder, directory=True)) != self._folder_id
                or _file_id(_database_location(self.folder)) != self._database_id):
            raise CorpusDriveUnavailable("Corpus drive unavailable")

    def _identity(self, report):
        identity = (report.physical_request, report.owner, report.a2)
        if report.genesis != self.genesis or any(type(value) is not str or not value for value in identity):
            raise ValueError("Report identity differs from this corpus")
        return identity

    def write_centile(self, report, index, gaps, verify, *, check_tip=None):
        """Return saved, present, conflict, invalid, or unavailable after verification."""
        return self._write_centile(report, index, gaps, verify, retain_invalid=True, check_tip=check_tip)

    def write_received_centile(self, report, index, gaps, verify):
        """Accept only independently verified network data, without retaining bad payloads."""
        return self._write_centile(report, index, gaps, verify, retain_invalid=False)

    def _write_centile(self, report, index, gaps, verify, *, retain_invalid, check_tip=None):
        # The writer already owns an open connection. Check its exact file ID
        # here and recheck the full volume binding at scan and deletion boundaries.
        if _file_id(_plain(self.path)) != self._database_id:
            raise CorpusDriveUnavailable("Corpus drive unavailable")
        identity = self._identity(report)
        if type(index) is not int or not 0 <= index < 100:
            raise ValueError("Invalid corpus centile")
        try:
            encoded = _pack(gaps)
        except (TypeError, ValueError):
            return "invalid"
        result = verify(report, index, _unpack(encoded))
        if result is None:
            return "unavailable"
        if result is not True and not retain_invalid:
            return "invalid"
        db = self._db
        with db:
            db.execute("BEGIN IMMEDIATE")
            row = db.execute(REPORT_SQL, identity).fetchone()
            report_id = row[0] if row is not None else None
            existing = db.execute("SELECT gaps FROM centiles WHERE report=? AND centile=?",
                                  (report_id, index)).fetchone()
            if existing is not None and existing[0] == encoded:
                if check_tip is not None and not check_tip():
                    return "unavailable"
                return "present" if result is True else "invalid"
            if report_id is None:
                report_id = db.execute("INSERT INTO reports (physical_request, owner, a2) VALUES (?,?,?)",
                                       identity).lastrowid
            if existing is None and result is True:
                db.execute("INSERT INTO centiles VALUES (?,?,?)", (report_id, index, encoded))
                outcome = "saved"
            else:
                db.execute("INSERT OR IGNORE INTO conflicts VALUES (?,?,?)", (report_id, index, encoded))
                outcome = "conflict"
            if check_tip is not None and not check_tip():
                db.rollback()
                return "unavailable"
            return outcome

    def _verified_rows(self, report, verify):
        db = self._db
        row = db.execute(REPORT_SQL, self._identity(report)).fetchone()
        valid, conflicts, unavailable = {}, set(), set()
        if row is not None:
            conflicts.update(index for index, in db.execute(
                "SELECT DISTINCT centile FROM conflicts WHERE report=?", row))
            for index, data in db.execute("SELECT centile, gaps FROM centiles WHERE report=?", row):
                try:
                    gaps = _unpack(data)
                    result = verify(report, index, gaps)
                except ValueError:
                    result = False
                if result is True:
                    valid[index] = gaps
                elif result is None:
                    unavailable.add(index)
                else:
                    conflicts.add(index)
        return valid, conflicts, unavailable

    def read_centiles(self, report, verify):
        """Return reverified centiles, including valid rows with zero gaps."""
        return self._verified_rows(report, verify)[0]

    def read_verified_centile(self, report, index, verify):
        """Read and reverify one durable centile. An empty tuple is a valid list."""
        if type(index) is not int or not 0 <= index < 100:
            raise ValueError("Invalid corpus centile")
        if _file_id(_plain(self.path)) != self._database_id:
            raise CorpusDriveUnavailable("Corpus drive unavailable")
        row = self._db.execute("""
            SELECT centiles.gaps FROM reports JOIN centiles ON centiles.report=reports.id
            WHERE physical_request=? AND owner=? AND a2=? AND centile=?
        """, (*self._identity(report), index)).fetchone()
        if row is None:
            return None
        try:
            gaps = _unpack(row[0])
        except ValueError:
            return None
        return gaps if verify(report, index, gaps) is True else None

    def durable_inventory(self):
        """List committed centiles for the last complete chain inventory, without reading gaps."""
        self.assert_available()
        rows = self._db.execute("""
            SELECT physical_request, owner, a2, (
                SELECT group_concat(centile) FROM centiles WHERE report=reports.id
            )
            FROM (SELECT DISTINCT report FROM chain_links) AS active
            JOIN reports ON id=active.report
        """)
        return {ReportIdentity(self.genesis, request, owner, a2): frozenset(map(int, indices.split(',')))
                for request, owner, a2, indices in rows if indices is not None}

    def read_coverage(self, report, verify):
        valid, conflicts, unavailable = self._verified_rows(report, verify)
        return Coverage(frozenset(valid), frozenset(conflicts), frozenset(unavailable))

    def counts_by_size(self, report, verify):
        return Counter(gap for gaps in self.read_centiles(report, verify).values() for _, gap in gaps)

    def save_inventory(self, anchor, reports, events, *, check_tip=None):
        """Replace the complete active inventory atomically, retaining scientific rows."""
        self.assert_available()
        _genesis(anchor)
        records = {report: (self._identity(report), _json(_fields(metadata, REPORT_FIELDS)))
                   for report, metadata in reports.items()}
        events = [(report, _json(_event(event))) for report, event in events]
        if records.keys() != {report for report, _ in events}:
            raise ValueError("Corpus inventory reports and chain links differ")
        db = self._db
        with db:
            db.executemany("""
                INSERT INTO reports (physical_request, owner, a2, metadata) VALUES (?,?,?,?)
                ON CONFLICT (physical_request, owner, a2) DO UPDATE SET metadata=excluded.metadata
            """, ((*identity, metadata) for identity, metadata in records.values()))
            ids = {report: db.execute(REPORT_SQL, identity).fetchone()[0]
                   for report, (identity, _) in records.items()}
            db.execute("DELETE FROM chain_links")
            db.executemany("INSERT INTO chain_links VALUES (?,?,?)",
                           ((sequence, ids[report], event) for sequence, (report, event) in enumerate(events)))
            db.execute("UPDATE recovery_state SET inventory_tip=? WHERE singleton=1", (anchor,))
            if check_tip is not None and check_tip() is False:
                raise ValueError("Chain changed during corpus inventory")

    def load_inventory(self):
        db = self._db
        anchor, = db.execute("SELECT inventory_tip FROM recovery_state WHERE singleton=1").fetchone()
        if anchor is None:
            return None
        reports, events = {}, []
        for request, owner, a2, metadata, event in db.execute("""
            SELECT physical_request, owner, a2, metadata, event FROM chain_links
            JOIN reports ON id=report ORDER BY sequence
        """):
            identity = ReportIdentity(self.genesis, request, owner, a2)
            if identity not in reports:
                reports[identity] = _fields(json.loads(metadata), REPORT_FIELDS)
            events.append((identity, _event(json.loads(event))))
        return anchor, reports, events

    def deletion_confirmation(self):
        self.assert_available()
        return _confirmation(self.root, self.genesis, self._db)

    def delete_corpus(self, confirmation):
        """Remove only the inspected database files of the explicitly confirmed corpus."""
        if type(confirmation) is not dict or self.deletion_confirmation() != confirmation:
            raise CorpusDeletionRefused("Confirmed corpus location or identity changed")
        if any(path.name not in DATABASE_FILES for path in self.folder.iterdir()):
            raise CorpusDeletionRefused("Corpus folder contains unrelated files")
        self._db.close()
        self._db = None
        self.assert_available()
        # Isolate the checked directory name before unlinking any of its files.
        quarantine = self.root / ("." + self.genesis + "-deleting-" + uuid4().hex)
        self.folder.rename(quarantine)
        if (_binding(self.root) != confirmation["binding"]
                or _file_id(_plain(quarantine, directory=True)) != confirmation["folder_id"]
                or _file_id(_database_location(quarantine)) != confirmation["database_id"]):
            raise CorpusDeletionRefused("Confirmed corpus location or identity changed")
        files = list(quarantine.iterdir())
        if any(path.name not in DATABASE_FILES for path in files):
            raise CorpusDeletionRefused("Corpus folder contains unrelated files")
        for path in files:
            _plain(path)
        for path in files:
            path.unlink()
        quarantine.rmdir()
