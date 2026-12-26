"""Local inventory, import and user-initiated Recovery for an opted-in full node."""
import argparse
from http.client import HTTPException
import json
import os
from pathlib import Path
import shutil
import sqlite3
import stat
import time

from pgn_session import atomic_bytes


def _read_object(path):
    with path.open('rb') as stream:
        raw = stream.read(16 * 1024 * 1024 + 1)
    if len(raw) > 16 * 1024 * 1024:
        raise ValueError('Recovery state exceeds its size limit')
    value = json.loads(raw)
    if not isinstance(value, dict):
        raise ValueError('Recovery state must be an object')
    return value


def _write_object(path, value, *, durable=True):
    atomic_bytes(path, (json.dumps(value, separators=(',', ':'), allow_nan=False) + '\n').encode(),
                 durable=durable)


def _snapshot(tickets, *, status=None, free_bytes=None):
    return dict(tickets=tickets, peers=None, phase=None, work=None, measuredHundredthTime=None,
                freeBytes=free_bytes, transfers=[], refreshStep='', status=status)


def _prior_tickets(path):
    try:
        rows = _read_object(path).get('tickets')
        return rows if isinstance(rows, list) else None
    except (OSError, ValueError):
        return None


def _ticket_state(report, coverage, unavailable):
    identity = report.identity
    unavailable = (coverage.unavailable | unavailable) - coverage.verified
    return dict(id=report.ticket_number, number=str(report.ticket_number),
                report=[identity.physical_request, identity.owner, identity.a2],
                start=str(report.start), end=str(report.end), auditDate=report.metadata.get('audit_date'),
                local=len(coverage.verified) == 100, source=None, sourceName='',
                verified=sorted(index + 1 for index in coverage.verified),
                conflicts=sorted(index + 1 for index in coverage.conflicts),
                unavailable=sorted(index + 1 for index in unavailable))


class BackgroundCore:
    """One loopback request at a time, with a quiet interval between requests."""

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
            self.ready_at = now + min(0.25, max(0.015, 3 * (now - began)))


def scan_local(role, enabled, root, genesis, state_file, rpc, local_roots=(), *,
               create_default=False, unavailable_location=False, publish=None, replication=None):
    if role != 'full_node' or not enabled:
        return None

    from extra_corpus_chain import Inventory, ScanIncomplete, read_inventory
    from extra_corpus_store import CorpusDriveUnavailable, CorpusStore, CorpusWriterBusy
    from extra_corpus_verification import (
        LocalGapsUnavailable, find_local_ticket_folders, local_centiles, local_ticket_roots,
        read_reference, verify_centile,
    )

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
            inventory = read_inventory(rpc, genesis, previous=previous)
            source_roots = local_ticket_roots(local_roots)
            state_tickets = []
            next_transfer = 0
            for identity, report in inventory.reports.items():
                if replication is not None and time.monotonic() >= next_transfer:
                    _transfer(replication, store)
                    next_transfer = time.monotonic() + 0.1
                # Resolve the reference on demand. A completely absent ticket
                # has no data to verify and needs no historical block read.
                reference = None
                resolved = False
                unavailable = set()
                verified_sources = {}

                def verify(candidate, index, gaps):
                    nonlocal resolved, reference
                    if candidate != identity:
                        return None
                    if not resolved:
                        reference = read_reference(rpc, report)
                        resolved = True
                    # The readback still decodes the durable row. Reuse an
                    # affirmative result only when those exact pairs match.
                    if index in verified_sources and verified_sources[index] == gaps:
                        return True
                    valid = verify_centile(reference, index, gaps)
                    if valid is True:
                        verified_sources[index] = gaps
                    return valid

                for folder in find_local_ticket_folders(report, source_roots):
                    try:
                        for index, gaps in enumerate(local_centiles(folder, report.start, report.end)):
                            if gaps is None:
                                unavailable.add(index)
                            else:
                                store.write_centile(identity, index, gaps, verify)
                    except LocalGapsUnavailable:
                        continue
                coverage = store.read_coverage(identity, verify)
                if report.inclusion_block is None or (resolved and reference is None):
                    unavailable.update(range(100))
                state_tickets.append(_ticket_state(report, coverage, unavailable))

            store.assert_available()
            free_bytes = shutil.disk_usage(root).free
            store.save_inventory(inventory.tip,
                                 {key: report.metadata for key, report in inventory.reports.items()},
                                 inventory.events, check_tip=lambda: inventory.is_current(rpc))
            if replication is not None:
                replication.bind(inventory, store)
            state = _snapshot(state_tickets, free_bytes=free_bytes)
            if publish is None:
                _write_object(state_file, state, durable=False)
            else:
                publish(state, inventory)
            return state
    except CorpusWriterBusy:
        # A concurrent scan must not publish over the owner's snapshot.
        return None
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

    state = _snapshot(_prior_tickets(state_file), status=status)
    if publish is None:
        _write_object(state_file, state, durable=False)
    else:
        publish(state, None)
    return state


def _transfer(replication, store):
    from horizon_core_rpc import CoreRpcError, CoreRpcUnavailable

    if not replication.available:
        return
    try:
        replication.step(store)
    except CoreRpcError as error:
        # Older local Cores can still run the existing local scan.
        if error.code == -32601:
            replication.available = False
        else:
            raise
    except CoreRpcUnavailable:
        pass


def watch_local(root, genesis, state_file, rpc, local_roots, *, create_default, unavailable_location):
    from extra_corpus_miner import RetainedMinerReports
    from extra_corpus_replication import Replication
    from extra_corpus_store import CorpusStore

    replication = Replication(rpc, genesis, miner=RetainedMinerReports(genesis, local_roots))
    while True:
        snapshot = scan_local('full_node', True, root, genesis, state_file, rpc, local_roots,
                              create_default=create_default, unavailable_location=unavailable_location,
                              replication=replication)
        next_scan = time.monotonic() + 60
        if snapshot is None or snapshot.get('status') is not None or not replication.inventory:
            time.sleep(5)
            continue
        try:
            binding = _read_object(state_file.with_name('corpus-binding.json'))
            while time.monotonic() < next_scan and replication.available:
                # Release the writer between slices so a local recovery worker can commit.
                with CorpusStore(root, genesis, expected_binding=binding, create=False) as store:
                    release = time.monotonic() + 1
                    while time.monotonic() < release:
                        _transfer(replication, store)
                        time.sleep(0.05 if replication.roles else 0.25)
                time.sleep(0.05)
            if not replication.available:
                time.sleep(max(0, next_scan - time.monotonic()))
        except (OSError, sqlite3.Error, ValueError, RuntimeError):
            # Reopen through the checked location and rescan following a failed commit or RPC.
            time.sleep(2)


def _background_priority():
    if os.name == 'nt':
        import ctypes
        from ctypes import wintypes
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.GetCurrentProcess.restype = wintypes.HANDLE
        kernel.SetPriorityClass.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        kernel.SetPriorityClass.restype = wintypes.BOOL
        if not kernel.SetPriorityClass(kernel.GetCurrentProcess(), 0x00100000):  # PROCESS_MODE_BACKGROUND_BEGIN
            raise ctypes.WinError(ctypes.get_last_error())
    else:
        os.nice(10)


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('scan', 'serve', 'watch', 'confirm-delete', 'delete'))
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
    args = parser.parse_args(argv)
    if args.action in ('scan', 'serve', 'watch'):
        if args.role != 'full_node' or not args.enabled:
            return 0
        if args.port is None or args.cookie is None or args.state is None:
            parser.error('scan requires the verified local Core connection and a state file')
        if args.action == 'serve' and args.bundle is None:
            parser.error('serve requires the installed engine bundle')
        from horizon_core_rpc import CoreRpc
        _background_priority()
        rpc = CoreRpc(args.port, args.cookie, args.genesis, '', exact_amounts=True)
        try:
            background_rpc = BackgroundCore(rpc)
            scan = lambda publish: scan_local(
                args.role, args.enabled, args.root, args.genesis, args.state, background_rpc,
                args.local_root, create_default=args.create_default,
                unavailable_location=args.unavailable, publish=publish)
            if args.action == 'scan':
                scan(None)
            elif args.action == 'watch':
                watch_local(args.root, args.genesis, args.state, background_rpc, args.local_root,
                            create_default=args.create_default, unavailable_location=args.unavailable)
            else:
                from extra_corpus_recovery import serve
                serve(args.state, args.root, args.genesis, background_rpc, scan, args.bundle)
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
