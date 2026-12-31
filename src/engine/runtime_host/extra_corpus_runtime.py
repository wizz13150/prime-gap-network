"""Local inventory, import and user-initiated Recovery for an opted-in full node."""
import argparse
from contextlib import closing
from dataclasses import replace
from http.client import HTTPException
import json
import os
from pathlib import Path
import shutil
import sqlite3
import stat
import time

from pgn_session import atomic_bytes

STATE_BYTES = 64 * 1024 * 1024  # some 90,000 tickets, as in horizon_corpus.h


def _read_object(path):
    with path.open('rb') as stream:
        raw = stream.read(STATE_BYTES + 1)
    if len(raw) > STATE_BYTES:
        raise ValueError('Recovery state exceeds its size limit')
    value = json.loads(raw)
    if not isinstance(value, dict):
        raise ValueError('Recovery state must be an object')
    return value


def _write_object(path, value, *, durable=True):
    atomic_bytes(path, _json_bytes(value) + b'\n', durable=durable)


def _json_bytes(value):
    return json.dumps(value, separators=(',', ':'), allow_nan=False).encode()


def _snapshot(tickets, *, status=None, free_bytes=None):
    return dict(tickets=tickets, peers=None, phase=None, work=None, measuredHundredthTime=None,
                freeBytes=free_bytes, transfers=[], refreshStep='', status=status)


def _prior_tickets(path):
    try:
        rows = _read_object(path).get('tickets')
        return rows if isinstance(rows, list) else None
    except (OSError, ValueError):
        return None


def _ticket_state(report, verified=(), conflicts=()):
    identity = report.identity
    unverifiable = set(range(1, 101)) if report.inclusion_block is None else set()
    return dict(id=report.ticket_number, number=str(report.ticket_number),
                report=[identity.physical_request, identity.owner, identity.a2],
                start=str(report.start), end=str(report.end), auditDate=report.metadata.get('audit_date'),
                local=len(verified) == 100, source=None, sourceName='',
                verified=sorted(verified), conflicts=sorted(conflicts),
                unavailable=sorted(unverifiable.difference(verified)))


def _stored_coverage(store):
    """The hundredths on the disk, by report. Each was checked before it was written, and is again before it is sent."""
    with closing(sqlite3.connect(store.path.as_uri() + '?mode=ro', uri=True, timeout=0)) as db:
        rows = db.execute("""
            SELECT physical_request, owner, a2,
                   (SELECT group_concat(centile + 1) FROM centiles WHERE report=reports.id),
                   (SELECT group_concat(DISTINCT centile + 1) FROM conflicts WHERE report=reports.id)
            FROM reports
        """)
        return {tuple(key): [tuple(map(int, indices.split(','))) if indices else () for indices in lists]
                for *key, verified, conflicts in rows for lists in [(verified, conflicts)]}


class BackgroundCore:
    """One loopback request at a time, then as long a silence: the node keeps half its time for everything else."""

    def __init__(self, rpc):
        self.rpc = rpc
        self.ready_at = 0.0

    def call(self, method, params=None):
        time.sleep(max(0.0, self.ready_at - time.monotonic()))
        began = time.monotonic()
        try:
            return self.rpc.call(method, params)
        except HTTPException as error:
            raise OSError('Incomplete local Core reply') from error
        finally:
            now = time.monotonic()
            self.ready_at = now + min(0.25, now - began)


def read_only(path):
    """The lists a Lens without the extra corpus asks for: every ticket paid to these scripts, and these tickets."""
    try:
        value = _read_object(path)
    except (OSError, ValueError):
        return frozenset(), ()
    owners, tickets = value.get('owners'), value.get('tickets')
    owners = frozenset(o.lower() for o in owners if isinstance(o, str)) if isinstance(owners, list) else frozenset()
    tickets = tuple(t for t in tickets if type(t) is int) if isinstance(tickets, list) else ()
    return owners, tickets


def _restricted(inventory, only, held):
    """The same chain, with those reports alone: the tickets on screen first, then the newest. What is held stays offered."""
    owners, tickets = only
    seen = set(tickets)
    chosen = [(key, report) for key, report in inventory.reports.items()
              if report.ticket_number in seen or key.owner.lower() in owners
              or (key.physical_request, key.owner, key.a2) in held]
    chosen.sort(key=lambda item: (item[1].ticket_number not in seen, -item[1].ticket_number))
    return replace(inventory, reports=dict(chosen))


def scan_local(root, genesis, state_file, rpc, publish, *, create_default=False, unavailable_location=False,
               replication=None, progress=None, only=None):
    """Compare the chain with the lists on the disk. `only`: what read_only() returned, None for every ticket."""
    from extra_corpus_chain import Inventory, ScanIncomplete, read_inventory
    from extra_corpus_store import CorpusDriveUnavailable, CorpusStore, CorpusWriterBusy

    state_file = Path(state_file)
    state_file.parent.mkdir(parents=True, exist_ok=True)
    pin_path = state_file.with_name('corpus-binding.json')
    store = None
    try:
        if unavailable_location:
            raise CorpusDriveUnavailable('Corpus drive unavailable')
        try:
            binding = _read_object(pin_path)
        except FileNotFoundError:
            binding = None
        root = Path(root)
        if create_default and binding is None and not root.exists():
            # Only the built-in location may be initialized before it is opened.
            # The parent must already exist and must resolve without indirection.
            parent = root.parent
            if (not root.is_absolute() or parent.resolve(strict=True) != parent
                    or getattr(parent.lstat(), 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
                raise CorpusDriveUnavailable('Corpus drive unavailable')
            root.mkdir(exist_ok=True)

        with CorpusStore(root, genesis, expected_binding=binding) as store:
            if binding is None:
                _write_object(pin_path, store.binding)
            previous = store.load_inventory()
            if previous is not None:
                anchor, _, events = previous
                try:
                    header = rpc.call('getblockheader', [anchor, True])
                    at = header['height']
                    previous = (Inventory(anchor, at, {}, tuple(events))
                                if header['hash'] == anchor and type(at) is int and at >= 0 else None)
                except (OSError, RuntimeError, KeyError, TypeError, ValueError):
                    previous = None
            inventory = read_inventory(rpc, genesis, previous=previous, progress=progress)
            coverage = _stored_coverage(store)
            whole = inventory
            if only is not None:
                inventory = _restricted(whole, only, {key for key, found in coverage.items() if found[0]})
            state_tickets = [
                _ticket_state(report, *coverage.get((key.physical_request, key.owner, key.a2), ()))
                for key, report in inventory.reports.items()]
            state_tickets.sort(key=lambda row: (row['id'], row['report']))
            store.assert_available()
            free_bytes = shutil.disk_usage(root).free
            store.save_inventory(whole.tip,
                                 {key: report.metadata for key, report in whole.reports.items()},
                                 whole.events, check_tip=lambda: whole.is_current(rpc))
            if replication is not None:
                replication.bind(inventory, store)
            publish(_snapshot(state_tickets, free_bytes=free_bytes), inventory)
            return
    except CorpusWriterBusy:
        # A concurrent scan must not publish over the owner's snapshot.
        return
    except (CorpusDriveUnavailable, FileNotFoundError):
        status = 'Corpus drive unavailable'
    except (OSError, sqlite3.Error):
        status = 'Corpus storage unavailable'
        if store is not None:
            try:
                store.assert_available()
            except CorpusDriveUnavailable:
                status = 'Corpus drive unavailable'
    except (ScanIncomplete, ValueError):
        status = 'Scan incomplete'

    publish(_snapshot(_prior_tickets(state_file), status=status), None)


def pump_replication(replication, store, preferred):
    from horizon_core_rpc import CoreRpcError, CoreRpcUnavailable

    if not replication.available:
        return
    try:
        replication.step(store, preferred=preferred)
    except CoreRpcError as error:
        # Older local Cores can still run the existing local scan.
        if error.code == -32601:
            replication.available = False
        else:
            raise
    except CoreRpcUnavailable:
        pass


def _background_priority():
    if os.name == 'nt':
        import ctypes
        from ctypes import wintypes
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.GetCurrentProcess.restype = wintypes.HANDLE
        kernel.SetPriorityClass.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        kernel.SetPriorityClass.restype = wintypes.BOOL
        # PROCESS_MODE_BACKGROUND_BEGIN would also hold this program in 32 MB: it then spends its time paging.
        if not kernel.SetPriorityClass(kernel.GetCurrentProcess(), 0x40):  # IDLE_PRIORITY_CLASS
            raise ctypes.WinError(ctypes.get_last_error())
    else:
        os.nice(10)


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('serve', 'confirm-delete', 'delete'))
    parser.add_argument('--root', required=True, type=Path)
    parser.add_argument('--genesis', required=True)
    parser.add_argument('--role', choices=('full_node', 'light_miner'))
    parser.add_argument('--enabled', action='store_true')
    parser.add_argument('--create-default', action='store_true')
    parser.add_argument('--unavailable', action='store_true')
    parser.add_argument('--port', type=int)
    parser.add_argument('--cookie', type=Path)
    parser.add_argument('--state', type=Path)
    parser.add_argument('--local-root', action='append', type=Path, default=[])
    parser.add_argument('--confirmation')
    parser.add_argument('--bundle', type=Path)
    parser.add_argument('--only', type=Path)
    args = parser.parse_args(argv)
    if args.action == 'serve':
        if args.role != 'full_node' or not args.enabled:
            return 0
        if args.port is None or args.cookie is None or args.state is None:
            parser.error('serve requires the verified local Core connection and a state file')
        if args.bundle is None:
            parser.error('serve requires the installed engine bundle')
        from horizon_core_rpc import CoreRpc
        _background_priority()
        rpc = CoreRpc(args.port, args.cookie, args.genesis, '', exact_amounts=True)
        try:
            background_rpc = BackgroundCore(rpc)
            def scan(publish, **known):
                scan_local(args.root, args.genesis, args.state, background_rpc, publish,
                           create_default=args.create_default, unavailable_location=args.unavailable,
                           only=read_only(args.only) if args.only is not None else None, **known)

            from extra_corpus_recovery import closing_with_horizon, serve
            serve(args.state, args.root, args.genesis, background_rpc, scan, args.bundle, args.local_root,
                  closing=closing_with_horizon(), only=args.only)
        finally:
            rpc.cancel_all()
        return 0

    from extra_corpus_store import CorpusStore, read_deletion_confirmation
    try:
        if args.action == 'confirm-delete':
            print(json.dumps(read_deletion_confirmation(args.root, args.genesis), separators=(',', ':')))
        else:
            if args.confirmation is None:
                parser.error('delete requires the exact recorded confirmation')
            with CorpusStore(args.root, args.genesis, create=False) as store:
                store.delete_corpus(json.loads(args.confirmation))
        return 0
    except (OSError, ValueError, sqlite3.Error) as error:
        print(str(error)[:300])
        return 1
