"""Read and share the miner's existing, retained Gold reports in the background."""

from collections import OrderedDict
from dataclasses import dataclass
import json
import os
from pathlib import Path
from queue import Empty, Queue
import re
import sqlite3
import sys
from threading import get_native_id
from time import monotonic

from compact_audit_worker import compact_report_path, read_state
from extra_corpus_verification import local_centiles, local_ticket_roots
from extra_corpus_store import ReportIdentity
from extra_corpus_wire import chunks, decode, parse_indices, parse_report, parse_token, report_key
from gold_audit_proof import GoldReport
from report_commitment import MAX_REPORT_BYTES, verify_report_reveal
from self_reservations import native_ticket_id


_REPORT_FILE = re.compile(r"[0-9a-f]{64}\.json")
SCAN_SECONDS = 15
WRITE_INTERVAL = .25
CONNECTION_RETRY_SECONDS = 15


@dataclass(frozen=True)
class RetainedReport:
    identity: ReportIdentity
    folder: Path
    report_root: str


class RetainedMinerReports:
    """The staged-report receipt is the handoff. This reader creates no files."""

    def __init__(self, genesis, roots, clock=monotonic):
        self.genesis, self.roots, self.clock = genesis, roots, clock
        self._scan = iter(())
        self._complete = OrderedDict()
        self._next_scan = 0

    def _read(self, root, receipt):
        try:
            if receipt.is_symlink():
                return None
            state = read_state(receipt)
            if (state["genesis"] != self.genesis or not state.get("staged_parent") or not state.get("deposit")
                    or state["request"] + ".json" != receipt.name):
                return None
            report = GoldReport(self.genesis, state["request"], state["range"], state["round"], state["owner"],
                                state["count_root"], state["scientific_root"], state.get("assigned_ticket"))
            identity = ReportIdentity(self.genesis, report.request, report.owner, report.identity[::-1].hex())
            ticket = native_ticket_id(identity.physical_request)
            if state["ticket"] != ticket:
                return None
            folder = root / "tickets" / ticket
            if folder.is_symlink() or folder.parent.is_symlink():
                return None
            return RetainedReport(identity, folder, state["report_root"])
        except (OSError, KeyError, TypeError, ValueError):
            return None

    def _receipts(self):
        for root in local_ticket_roots(self.roots):
            directory = root / "compact-audits"
            try:
                if directory.is_symlink():
                    continue
                with os.scandir(directory) as entries:
                    for entry in entries:
                        if _REPORT_FILE.fullmatch(entry.name) and entry.is_file(follow_symlinks=False):
                            yield root, Path(entry.path), entry.stat(follow_symlinks=False).st_mtime_ns
            except OSError:
                continue

    def next_push(self):
        """Advance discovery by a bounded batch, including receipts from before restart."""
        now = self.clock()
        for _ in range(32):
            entry = next(self._scan, None)
            if entry is None:
                if now < self._next_scan:
                    return None
                self._next_scan = now + SCAN_SECONDS
                self._scan = self._receipts()
                continue
            root, receipt, version = entry
            if self._complete.get(receipt) == version:
                continue
            report = self._read(root, receipt)
            if report is None:
                continue
            self._complete[receipt] = version
            self._complete.move_to_end(receipt)
            if len(self._complete) > 16384:
                self._complete.popitem(last=False)
            return report
        return None

    def frames(self, kind, report, indices=None, token=None):
        try:
            sealed = report.folder / "network-report.json"
            if sealed.is_symlink():
                return
            with sealed.open("rb") as stream:
                raw = stream.read(MAX_REPORT_BYTES + 1)
            if len(raw) > MAX_REPORT_BYTES:
                return
            body = verify_report_reveal(json.loads(raw), report.report_root)
            if (body["genesis"] != self.genesis or body["request_id"] != report.identity.physical_request
                    or body["ticket"] != report.folder.name):
                return
            computed = body["computed"]
            centiles = local_centiles(report.folder, int(computed["start"]), int(computed["end"]))
            rows = ((index, gaps) for index, gaps in enumerate(centiles)
                    if gaps is not None and (indices is None or index in indices))
            yield from chunks(kind, report.identity, rows, token)
        except (OSError, KeyError, TypeError, ValueError, sqlite3.Error):
            return

    def reply(self, identity, indices, token):
        for root in local_ticket_roots(self.roots):
            report = self._read(root, compact_report_path(root, identity.physical_request))
            if report is not None and report_key(report.identity) == report_key(identity):
                yield from self.frames('data', report, indices, token)
                return


def _lower_thread_priority():
    try:
        if os.name == 'nt':
            import ctypes
            from ctypes import wintypes
            kernel = ctypes.WinDLL('kernel32', use_last_error=True)
            kernel.GetCurrentThread.restype = wintypes.HANDLE
            kernel.SetThreadPriority.argtypes = [wintypes.HANDLE, ctypes.c_int]
            kernel.SetThreadPriority(kernel.GetCurrentThread(), 0x00010000)  # THREAD_MODE_BACKGROUND_BEGIN
        elif sys.platform == 'linux':
            os.setpriority(os.PRIO_PROCESS, get_native_id(), 10)
    except OSError:
        pass


def _reply(reports, payload):
    try:
        request = decode(payload.decode('ascii'))
        if request.keys() != {'t', 'r', 'i', 'q'} or request['t'] != 'ask':
            return iter(())
        identity = parse_report(request['r'])
        indices = parse_indices(request['i'])
        token = parse_token(request['q'])
    except (ValueError, RecursionError):
        return iter(())
    return reports.reply(identity, frozenset(indices), token)


def _share_connection(connection, inbox, reports, stop):
    push = answer = iter(())
    while not stop.is_set() and not connection.closed.is_set():
        frame = next(answer, None)
        if frame is None:
            try:
                payload = inbox.get_nowait()
            except Empty:
                payload = None
            if payload is not None:
                answer = _reply(reports, payload)
                frame = next(answer, None)
        if frame is None:
            frame = next(push, None)
            if frame is None:
                report = reports.next_push()
                if report is not None:
                    push = reports.frames('push', report)
                    frame = next(push, None)
        if frame is not None:
            connection.send_corpus(frame)
        stop.wait(WRITE_INTERVAL if frame is not None else 1)


def share_light_corpus(finder, reports, stop):
    """The miner sends without requesting lists or waiting for their receipt."""
    from light_peer_client import PeerConnection

    _lower_thread_priority()
    while not stop.is_set():
        endpoint = finder.corpus_peer()
        if endpoint is None:
            stop.wait(5)
            continue
        inbox = Queue(maxsize=8)
        connection = None
        try:
            connection = PeerConnection(*endpoint, corpus_inbox=inbox)
            _share_connection(connection, inbox, reports, stop)
        except OSError:
            pass
        finally:
            if connection is not None:
                connection.close()
        stop.wait(CONNECTION_RETRY_SECONDS)
