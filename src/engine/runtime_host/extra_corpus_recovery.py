"""Voluntary, one-centile-at-a-time recovery on an opted-in full node."""
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, nullcontext
from datetime import date
import math
import os
from pathlib import Path
import re
import sqlite3
from threading import Event, Thread
import time

from extra_corpus_runtime import _json_bytes, _read_object, _snapshot, _write_object, pump_replication
from extra_corpus_store import CorpusDriveUnavailable, CorpusStore, CorpusWriterBusy
from extra_corpus_verification import (
    LocalGapsUnavailable, centile_fingerprints, find_local_ticket_folders, local_centiles, local_ticket_roots,
    read_reference, verify_centile,
)
from pgn_native_contract import OPENCL_ARCHITECTURE, TURING_ARCHITECTURE, opencl_identity
from pgn_session import atomic_bytes
from self_reservations import native_ticket_id


_RUNNING = ('running', 'resumed')
_CENTILES = frozenset(range(1, 101))
_CUDA_ID = re.compile(r'GPU-[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}', re.I)
RECOVERY_ARCHITECTURES = (OPENCL_ARCHITECTURE, TURING_ARCHITECTURE, 86, 89, 120)
_COMMAND_ID = re.compile(r'[A-Za-z0-9-]{1,100}')
_PEER_PENDING = frozenset(('available', 'requested', 'receiving'))

CLOSE_SECONDS = 10


def _device_identity(value):
    return isinstance(value, str) and (_CUDA_ID.fullmatch(value) is not None or opencl_identity(value))


def recovery_device_architecture(device, architecture):
    return (type(architecture) is int and architecture in RECOVERY_ARCHITECTURES
            and _device_identity(device) and (architecture == OPENCL_ARCHITECTURE) == opencl_identity(device))


def _rate_key(device):
    return device if opencl_identity(device) else device.lower()


def _optional_object(path):
    try:
        return _read_object(path)
    except (OSError, ValueError):
        return None


def _positive(value, ceiling):
    if type(value) is not int or not 1 <= value <= ceiling:
        raise ValueError('Invalid Recovery selection')
    return value


def _ticket_number(value):
    if not isinstance(value, str) or re.fullmatch(r'[0-9]{1,20}', value) is None:
        raise ValueError('Invalid ticket number')
    return _positive(int(value), (1 << 64) - 1)


def _scope(value):
    if not isinstance(value, dict):
        raise ValueError('Invalid Recovery selection')
    kind = value.get('kind')
    if kind == 'all':
        return kind, None, None
    if kind == 'count':
        return kind, _positive(value.get('count'), (1 << 64) - 1), None
    if kind == 'duration':
        return kind, _positive(value.get('seconds'), 365 * 86400), None
    if kind == 'zone':
        first, last = _ticket_number(value.get('start')), _ticket_number(value.get('end'))
    elif kind == 'dates':
        first, last = value.get('start'), value.get('end')
        if any(not isinstance(day, str) or date.fromisoformat(day).isoformat() != day
               for day in (first, last)):
            raise ValueError('Invalid audit date')
    else:
        raise ValueError('Invalid Recovery selection')
    if first > last:
        raise ValueError('Recovery range is reversed')
    return kind, first, last


def _key(row):
    return tuple(row['report'])


def _saved_job(path):
    job = _optional_object(path)
    if job is None:
        return None
    device, reports, seconds = job.get('device'), job.get('reports'), job.get('remaining')
    if (not _device_identity(device)
            or not isinstance(reports, list)
            or any(not isinstance(key, list) or len(key) != 3
                   or any(not isinstance(part, str) for part in key) for key in reports)
            or (seconds is not None and
                (type(seconds) not in (int, float) or not math.isfinite(seconds) or seconds < 0))):
        return None
    return job


def _holes(row, *, ignore_source=False):
    source = row.get('source')
    if row.get('local') is True:
        return []
    holes = _CENTILES.difference(row['verified'], row['conflicts'], row['unavailable'])
    if not ignore_source and isinstance(source, str) and source.lower() in _PEER_PENDING:
        holes = holes.difference(row.get('peerCentiles', _CENTILES))
    return sorted(holes)


def _selection(rows, kind, first, last):
    chosen = []
    for key, row in rows.items():
        if not _holes(row, ignore_source=True):
            continue
        if kind == 'zone' and not first <= row['id'] <= last:
            continue
        day = row.get('auditDate')
        if kind == 'dates' and (not day or not first <= day <= last):
            continue
        chosen.append(key)
        if kind == 'count' and len(chosen) == first:
            break
    return chosen


READ_AGAIN = 1  # seconds
_devices_read = {}


def _devices_file(path):
    """The last reading stands for a second when one fails: Horizon replaces this file every second, and a reading that
    met the replacement gave up a free card (the 3090 of Wizz, 1 Jan 2027)."""
    now, data = time.monotonic(), _optional_object(path)
    if data is not None:
        _devices_read[path] = now, data
        return data
    at, data = _devices_read.get(path, (0, {}))
    return data if now - at < READ_AGAIN else {}


def available_devices(path):
    data = _devices_file(Path(path))
    expires, devices = data.get('expires'), data.get('devices')
    now = time.time()
    if (type(expires) not in (int, float) or not now < expires <= now + 10
            or not isinstance(devices, list) or len(devices) > 32):
        return []
    valid = {}
    for gpu in devices:
        if (isinstance(gpu, dict) and recovery_device_architecture(gpu.get('id'), gpu.get('architecture'))
                and isinstance(gpu.get('name'), str) and type(gpu.get('idle')) is bool):
            valid[gpu['id'].lower()] = gpu
    return list(valid.values())


@contextmanager
def _service_lock(path):
    """The OS releases this lock even when Horizon kills the service."""
    with path.open('a+b') as handle:
        if handle.tell() == 0:
            handle.write(b'\0')
            handle.flush()
        handle.seek(0)
        if os.name == 'nt':
            import msvcrt
            try:
                msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
            except OSError as error:
                raise CorpusWriterBusy('Local Recovery service is already running') from error
        else:
            import fcntl
            try:
                fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError as error:
                raise CorpusWriterBusy('Local Recovery service is already running') from error
        yield


RECHECK = 600  # seconds: the chain and the drive are looked at again at least this often
OWN_TURN = 0.2  # seconds given at a time to the lists of this computer's miner
OWN_SHOWN = 30  # seconds between two writings of what this reading found


class _BlockOnce:
    """The reports of one block are read one after the other: the block itself is asked once."""

    def __init__(self, rpc):
        self.rpc, self.asked, self.block = rpc, None, None

    def call(self, method, params):
        if method != 'getblock':
            return self.rpc.call(method, params)
        if params != self.asked:
            self.block, self.asked = self.rpc.call(method, params), params
        return self.block


class RecoveryService:
    def __init__(self, path, root, genesis, rpc, scan, compute, *, clock=time.monotonic,
                 replication=None, executor=None, closing=None, local_roots=(), only=None):
        self.path, self.root, self.genesis = Path(path), Path(root), genesis
        self.rpc, self.scan, self.compute, self.clock = rpc, scan, compute, clock
        self.own_blocks = _BlockOnce(rpc)
        self.job_path = self.path.with_name('state-job.json')
        self.device_path = self.path.with_name('state-devices.json')
        self.rate_path = self.path.with_name('state-rates.json')
        self.commands = self.path.with_name(self.path.stem + '.commands')
        self.state = _optional_object(self.path) or _snapshot(None)
        self.state.update(peers=None, transfers=[])  # those of the last run have left
        self.job = _saved_job(self.job_path)
        self.rates = {device: millis for device, millis in (_optional_object(self.rate_path) or {}).items()
                      if _device_identity(device) and type(millis) is int and millis > 0}
        self.inventory = None
        self.rows = {}
        self.reports = {}
        self.phase = 'complete' if self.job and self.job.get('complete') else 'stopped' if self.job else 'idle'
        self.work = None
        self.message = None
        self.last_command = None
        self.reference_key = self.reference = None
        self.queue = deque()
        self.started_at = None
        self.refresh_requested = True
        self.replication, self.executor = replication, executor
        self.closing = closing or Event()
        self.store = self.active = None
        self._discovery = None
        self.local_roots, self.own_roots = local_roots, ()
        self.own = deque()  # tickets of this computer's miner whose lists are still to be read
        self.own_read = {}  # what each reading could not give, what differed, and when to read again
        self.own_reading = None
        self._own_shown_at = 0
        self._encoded_rows = {}
        self._ticket_bytes = self._last_header = None
        self._command_check_at = self._nodes_at = 0
        self.only, self._only_seen = only, None  # the file that names the wanted lists; None: all of them

    def show_nodes(self):
        """What the other nodes hold and send, read once a second at most."""
        now = self.clock()
        if self.replication is None or now < self._nodes_at:
            return
        self._nodes_at = now + 1
        peers, transfers = self.replication.nodes(), []
        for transfer in self.replication.transfers():
            identity = transfer['ticket']
            row = self.rows.get((identity.physical_request, identity.owner, identity.a2))
            if row is not None:
                transfers.append(dict(transfer, ticket=row['id'], report=row['report']))
        if self.state.get('peers') != peers or self.state.get('transfers') != transfers:
            self.state.update(peers=peers, transfers=transfers)
            self.publish()

    def publish(self):
        devices = available_devices(self.device_path)
        device = self.job['device'] if self.job and self.phase != 'complete' else None
        estimate_gpu = device or next((gpu['id'] for gpu in devices if gpu['idle']), None)
        estimate = self.rates.get(_rate_key(estimate_gpu)) if estimate_gpu else None
        state = dict(self.state, phase=self.phase, work=self.work, workStatus=self.message,
                     device=device, devices=devices, lastCommand=self.last_command,
                     startedCommand=self.job.get('command') if self.job else None,
                     canStart=self.inventory is not None,
                     measuredHundredthTime=estimate,
                     measuredHundredthTimeByDevice={card.lower(): millis for card, millis in self.rates.items()})
        tickets = state.pop('tickets')
        header = _json_bytes(state)
        if self._ticket_bytes is None:
            if tickets is None:
                self._ticket_bytes = b'null'
            else:
                self._ticket_bytes = b'[' + b','.join(self._encode_row(row) for row in tickets) + b']'
            self._last_header = None
        if header != self._last_header:
            atomic_bytes(self.path, b''.join((header[:-1], b',"tickets":', self._ticket_bytes, b'}\n')),
                         durable=False)
            self._last_header = header

    def _encode_row(self, row):
        key = _key(row)
        if key not in self._encoded_rows:
            self._encoded_rows[key] = _json_bytes(row)
        return self._encoded_rows[key]

    def _dirty_row(self, row):
        self._encoded_rows.pop(_key(row), None)
        self._ticket_bytes = None

    def scanned(self, state, inventory):
        previous = self.state['tickets']
        # A new comparison changes the lists, not what the other nodes said.
        state = dict(state, peers=self.state.get('peers'), transfers=self.state.get('transfers') or [])
        self.state, self.inventory = state, inventory
        self.rows = {_key(row): row for row in state['tickets'] or ()}
        self.reports = {(identity.physical_request, identity.owner, identity.a2): report
                        for identity, report in inventory.reports.items()} if inventory else {}
        self.find_own()
        if previous != state['tickets']:
            self._ticket_bytes = None
            old_rows = {_key(row): row for row in previous or ()}
            self._encoded_rows = {key: encoded for key, encoded in self._encoded_rows.items()
                                  if key in self.rows and old_rows.get(key) == self.rows[key]}
        self.reference_key = self.reference = None
        if self.phase in _RUNNING:
            if inventory is None:
                self.stop('Scan incomplete')
            else:
                self.configure_queue()
        self.publish()

    def find_own(self):
        """The tickets this computer's miner computed, the newest first. A folder is read once, whatever the chain does."""
        if self.own:
            self.show_own()
        if self.own_reading is not None:  # cut by this comparison, it goes on at once
            del self.own_read[self.own[0]]
            self.own_reading = None
        self.own_roots = local_ticket_roots(self.local_roots)
        kept, waiting = set(), []
        for root in self.own_roots:
            try:
                kept.update(entry.name for entry in os.scandir(root / 'tickets'))
            except OSError:
                continue
        for key, report in self.reports.items():
            row = self.rows[key]
            if row['local']:
                continue
            unavailable, conflicts, again = self.own_read.get(key, ((), (), 0))
            row['unavailable'] = sorted(set(row['unavailable']).union(unavailable).difference(row['verified']))
            row['conflicts'] = sorted(set(row['conflicts']).union(conflicts))
            if (self.clock() >= again and report.inclusion_block is not None
                    and native_ticket_id(report.identity.physical_request) in kept):
                row.update(source='available', sourceName='Your miner')
                waiting.append(key)
        self.own = deque(sorted(waiting, key=lambda key: self.reports[key].inclusion_height, reverse=True))
        self.state['ownLists'] = len(self.own)

    def show_own(self):
        """Many rows changed: the snapshot is written again, no more often than this needs."""
        self._own_shown_at = self.clock() + OWN_SHOWN
        self._ticket_bytes = None
        self.state['ownLists'] = len(self.own)

    def read_own(self):
        """A short turn at the lists of this computer's miner. Mining, audits and orders never wait for it."""
        if not self.own or self.closing.is_set():
            return
        if self.store is None:
            self.store = self._open_store().__enter__()
        ends = time.monotonic() + OWN_TURN
        while self.own and time.monotonic() < ends:
            key = self.own[0]
            reading, self.own_reading = self.own_reading or self._read_own(key), None
            if next(reading, key) is not key:
                self.own_reading = reading
                continue
            self.own.popleft()
            row = self.rows[key]
            row.update(source=None, sourceName='')
            self._encoded_rows.pop(key, None)
            self._source(self.reports[key], row)
        if not self.own or self.clock() >= self._own_shown_at:
            self.show_own()
            self.publish()

    def _read_own(self, key):
        """Check, then commit, each hundredth the miner kept of one ticket. Yields between two of them."""
        report, row = self.reports[key], self.rows[key]
        # The miner may be packing this very folder: what could not be read is tried again later.
        self.own_read[key] = (), (), self.clock() + RECHECK
        reference = read_reference(self.own_blocks, report)
        if reference is None:
            row['unavailable'] = sorted(_CENTILES.difference(row['verified']))
            self.own_read[key] = row['unavailable'], (), self.clock() + RECHECK
            return
        lacking, read = set(), False
        for folder in find_local_ticket_folders(report, self.own_roots):
            try:
                for index, gaps in enumerate(local_centiles(folder, report.start, report.end)):
                    if index + 1 in row['verified']:
                        continue
                    if gaps is None:
                        lacking.add(index + 1)
                        continue
                    result = self.store.write_centile(
                        report.identity, index, gaps, lambda _, at, pairs: verify_centile(reference, at, pairs))
                    self._keep(row, index + 1, result)
                    if result in ('saved', 'present') and self.replication is not None:
                        self.replication.committed(report.identity, index, announce=False)
                    yield
                read = True
            except LocalGapsUnavailable:
                continue
        row['unavailable'] = sorted(lacking.difference(row['verified']))
        if read:
            self.own_read[key] = row['unavailable'], row['conflicts'], math.inf

    def save_job(self):
        _write_object(self.job_path, self.job)

    def configure_queue(self):
        self.queue = deque(key for key in map(tuple, self.job['reports']) if key in self.rows)

    def stop(self, message):
        if self.active is not None:
            self.active[-2].set()
        if self.job is not None and self.started_at is not None:
            self.charge_time()
        self.started_at = None
        self.phase, self.message = ('stopped' if self.job else 'idle'), message
        self.work = None
        self.publish()

    def charge_time(self):
        if self.job['remaining'] is not None:
            now = self.clock()
            self.job['remaining'] = max(0, self.job['remaining'] - (now - self.started_at))
            self.started_at = now
            self.save_job()

    def _active_device(self):
        key = self.job['device'].lower()
        return any(gpu['id'].lower() == key and gpu['idle'] for gpu in available_devices(self.device_path))

    def apply_command(self, command):
        action, identifier = command['action'], command['id']
        if self.job and self.job.get('command') == identifier:
            return
        if action == 'refresh':
            self.refresh_requested = True
        elif action == 'stop':
            if self.phase in _RUNNING:
                self.stop('Recovery stopped')
        elif action in ('start', 'resume'):
            if self.phase in _RUNNING:
                raise ValueError('Recovery is already running')
            if self.inventory is None:
                raise ValueError('A complete inventory is required')
            if action == 'start':
                kind, first, last = _scope(command.get('scope'))
                reports = _selection(self.rows, kind, first, last)
                if not reports:
                    raise ValueError('No recoverable hundredths in this selection')
                device = command.get('device')
                if device is not None and not _device_identity(device):
                    raise ValueError('Invalid GPU selection')
                selected = next((gpu['id'] for gpu in available_devices(self.device_path)
                                 if gpu['idle'] and (device is None or device.lower() == gpu['id'].lower())), None)
                if selected is None:
                    raise ValueError('No selected GPU is idle')
                self.job = dict(reports=reports, device=selected, command=identifier,
                                remaining=first if kind == 'duration' else None)
            else:
                if not self.job or self.job.get('complete') or self.job['remaining'] == 0:
                    raise ValueError('No paused Recovery job')
                if not self._active_device():
                    raise ValueError('The selected GPU is not idle')
                self.job['command'] = identifier
            self.save_job()
            self.configure_queue()
            self.started_at = self.clock()
            self.phase = 'running' if action == 'start' else 'resumed'
            self.message = None
        else:
            raise ValueError('Invalid Recovery action')

    def read_commands(self):
        for path in sorted(self.commands.glob('*.json')):
            if not _COMMAND_ID.fullmatch(path.stem):
                continue
            command = _optional_object(path) if path.stat().st_size <= 4096 else None
            try:
                if not command or command.get('id') != path.stem:
                    raise ValueError('Invalid Recovery command')
                self.apply_command(command)
                self.last_command = dict(id=path.stem, accepted=True)
            except (KeyError, TypeError, ValueError) as error:
                self.message = str(error)
                self.last_command = dict(id=path.stem, accepted=False)
            path.unlink(missing_ok=True)
            self.publish()

    def stop_requested(self):
        for path in self.commands.glob('*.json'):
            try:
                size = path.stat().st_size
            except FileNotFoundError:
                continue
            if not _COMMAND_ID.fullmatch(path.stem) or size > 4096:
                continue
            command = _optional_object(path)
            if command and command.get('id') == path.stem and command.get('action') == 'stop':
                return True
        return False

    def receive_checkpoint(self):
        now = time.monotonic()
        if self.phase in _RUNNING and now >= self._command_check_at:
            self._command_check_at = now + .05
            if self.stop_requested():
                self.read_commands()

    def should_continue(self):
        started = self.started_at
        return (self.phase in _RUNNING and started is not None and not self.closing.is_set() and self._active_device()
                and not self.stop_requested() and (self.job['remaining'] is None
                     or self.clock() - started < self.job['remaining']))

    def _finish(self):
        self.charge_time()
        self.phase = 'complete' if not self.message else 'stopped'
        self.started_at = None
        if self.phase == 'complete':
            self.job['complete'] = True
            self.save_job()
        self.work = None
        self.publish()

    def interrupted(self):
        if self.phase not in _RUNNING or self.closing.is_set() or self.stop_requested():
            return
        if self.job['remaining'] is not None and self.clock() - self.started_at >= self.job['remaining']:
            self._finish()
        else:
            self.stop('Recovery paused for mining or GPU unavailable')

    def _update_row(self, row, index, result):
        self._keep(row, index, result)
        self._dirty_row(row)

    def _keep(self, row, index, result):
        field = {'saved': 'verified', 'present': 'verified', 'conflict': 'conflicts',
                 'invalid': 'conflicts', 'unavailable': 'unavailable'}[result]
        row[field] = sorted(set(row[field]) | {index})
        if field == 'verified':
            row['unavailable'] = [other for other in row['unavailable'] if other != index]
            row['local'] = len(row['verified']) == 100
        self._encoded_rows.pop(_key(row), None)

    def _source(self, report, row, *, discovery=False):
        if self.replication is None or row.get('sourceName') == 'Your miner':
            return
        source, reserved = self.replication.source(report.identity, discovery=discovery)
        centiles = sorted(index + 1 for index in reserved)
        if row.get('source') != source or row.get('peerCentiles', []) != centiles:
            row['source'] = source
            if centiles:
                row['peerCentiles'] = centiles
            else:
                row.pop('peerCentiles', None)
            self._dirty_row(row)

    def _preferred(self):
        if self.phase not in _RUNNING or not self.queue:
            return None
        report = self.reports.get(self.queue[0])
        return report.identity if report is not None else None

    def transfer(self):
        replication = self.replication
        if replication is None or self.inventory is None:
            return
        preferred = self._preferred()
        if replication.available:
            if self.store is None:
                self.store = self._open_store().__enter__()
            replication.receive_checkpoint = self.receive_checkpoint
            pump_replication(replication, self.store, preferred)
        changes, replication.changed = replication.changed, set()
        received, replication.received = replication.received, {}
        if self._discovery is not None:
            changes.add(self._discovery)
        if preferred is not None:
            changes.add(preferred)
        self._discovery = preferred
        if not replication.available:
            changes.update(identity for offers in replication.have.values() for identity in offers)
            replication.have.clear()
        for identity in changes | received.keys():
            key = identity.physical_request, identity.owner, identity.a2
            if key not in self.rows or key not in self.reports:
                continue
            row = self.rows[key]
            for index in received.get(identity, ()):
                self._update_row(row, index + 1, 'saved')
            self._source(self.reports[key], row, discovery=identity == preferred)
        if self.active is not None:
            row, index, report, _, _, cancel, _ = self.active
            self._source(report, row, discovery=True)
            if index not in _holes(row):
                cancel.set()
        if self._ticket_bytes is None:
            self.publish()
        self.show_nodes()

    def _open_store(self):
        binding = _optional_object(self.path.with_name('corpus-binding.json'))
        if binding is None:
            raise CorpusDriveUnavailable('Corpus drive unavailable')
        return CorpusStore(self.root, self.genesis, create=False, expected_binding=binding)

    def advance(self):
        if self.active is not None:
            row, index, report, reference, began, cancel, future = self.active
            if not future.done():
                return
            self.active = None
            try:
                gaps = future.result()
            except InterruptedError:
                if not cancel.is_set():
                    self.interrupted()
                return
            except (OSError, RuntimeError, ValueError) as error:
                if not cancel.is_set():
                    self.stop('Recovery engine unavailable: ' + str(error)[:200])
                return
            if not cancel.is_set():
                self._save(row, index, report, reference, began, gaps)
            return
        if self.phase not in _RUNNING:
            return
        if not self.should_continue():
            self.interrupted()
            return
        for _ in range(min(64, len(self.queue))):
            key = self.queue.popleft()
            row = self.rows[key]
            if not _holes(row, ignore_source=True):
                continue
            self._source(self.reports[key], row, discovery=True)
            holes = _holes(row)
            if holes:
                self.queue.appendleft(key)
                index = holes[0]
                break
            # Ask about a newly selected report before moving past it.
            if self.replication is not None and self.replication.roles:
                self.queue.append(key)
                if self.work is not None:
                    self.work = None
                self.publish()
                return
            self.queue.append(key)
        else:
            if not self.queue:
                self._finish()
            return

        report = self.reports[key]
        if not self.inventory.is_current(self.rpc):
            self.refresh_requested = True
            self.stop('Verification unavailable')
            return
        if self.reference_key != key:
            self.reference = read_reference(self.rpc, report)
            self.reference_key = key
        if self.reference is None:
            row['unavailable'] = sorted(_CENTILES.difference(row['verified']))
            self._dirty_row(row)
            self.message = 'Verification unavailable'
            self.publish()
            return

        expected = self.reference.deposit.data[(index - 1) * 32:index * 32].hex()
        self.work = dict(ticket=row['id'], number=str(row['id']), report=row['report'],
                         current=index, step='compute', expected=expected)
        self.publish()
        began = self.clock()
        if self.executor is not None:
            cancel = Event()
            future = self.executor.submit(self.compute, report, index - 1, self.job['device'],
                                          lambda: not cancel.is_set() and self.should_continue())
            self.active = row, index, report, self.reference, began, cancel, future
            return
        try:
            gaps = self.compute(report, index - 1, self.job['device'], self.should_continue)
        except InterruptedError:
            self.interrupted()
            return
        except (OSError, RuntimeError, ValueError) as error:
            self.stop('Recovery engine unavailable: ' + str(error)[:200])
            return
        self._save(row, index, report, self.reference, began, gaps)

    def _save(self, row, index, report, reference, began, gaps):
        if not self.should_continue():
            self.interrupted()
            return

        self.work['step'] = 'check'
        expected, calculated = centile_fingerprints(reference, index - 1, gaps)
        self.work.update(expected=expected, calculated=calculated)
        self.publish()
        if not self.should_continue():
            self.interrupted()
            return

        valid = None if expected is None else calculated == expected
        self.work['step'] = 'saveAndShare'
        try:
            with (nullcontext(self.store) if self.store is not None else self._open_store()) as store:
                result = store.write_centile(report.identity, index - 1, gaps,
                                             lambda *_: valid,
                                             check_tip=lambda: self.inventory.is_current(self.rpc))
        except CorpusDriveUnavailable:
            self.stop('Corpus drive unavailable')
            return
        except (OSError, sqlite3.Error, CorpusWriterBusy):
            self.stop('Corpus storage unavailable')
            return
        if result == 'unavailable':
            self.refresh_requested = True
            self.stop('Verification unavailable')
            return
        self._update_row(row, index, result)
        if result in ('saved', 'present'):
            if self.replication is not None:
                self.replication.committed(report.identity, index - 1)
            elapsed = max(1, round(1000 * (self.clock() - began)))
            device = _rate_key(self.job['device'])
            prior = self.rates.get(device, elapsed)
            self.rates[device] = round(0.75 * prior + 0.25 * elapsed)
            _write_object(self.rate_path, self.rates)
        else:
            self.message = 'Fingerprint mismatch'
        self.charge_time()
        self.publish()

    def _nothing_new(self):
        """Without a new block the comparison would read the same chain again and find the same lists."""
        if self.inventory is None:
            return False
        try:
            return self.rpc.call('getbestblockhash', []) == self.inventory.tip
        except (OSError, RuntimeError, ValueError):
            return False

    def reading_chain(self, read, total):
        if self.closing.is_set():
            raise SystemExit(0)
        now = self.clock()
        if self.state.get('refreshStep') and total > 1 and now >= self._nodes_at:
            self._nodes_at = now + 1
            self.state['refreshStep'] = f'Reading the chain: block {read} of {total}'
            self.publish()

    def run(self):
        self.publish()
        next_scan = compared = self.clock()
        next_view = self.clock()
        devices = None
        while not self.closing.is_set():
            self.read_commands()
            self.look_only()
            exchanges = self.replication and (self.replication.pending or self.replication.replies)
            now = self.clock()
            scan_due = now >= next_scan and (not exchanges or now >= next_scan + 15)
            if scan_due and not self.refresh_requested and now < compared + RECHECK and self._nothing_new():
                scan_due, next_scan = False, now + 60
            if self.active is None and (self.refresh_requested or (self.phase not in _RUNNING and scan_due)):
                asked, self.refresh_requested = self.refresh_requested, False
                self.close_store()
                if asked:  # the comparison made every minute stays silent
                    self.state['refreshStep'] = 'Comparing the chain with your lists'
                    self.publish()
                try:
                    self.scan(self.scanned, replication=self.replication, progress=self.reading_chain)
                finally:
                    if self.state.get('refreshStep'):
                        self.state['refreshStep'] = ''
                        self.publish()
                compared = self.clock()
                next_scan = compared + 60
            try:
                self.transfer()
                self.read_own()
            except (OSError, sqlite3.Error, ValueError, RuntimeError):
                self.close_store()
                self.refresh_requested = True
                if self.phase in _RUNNING:
                    self.stop('Corpus storage unavailable')
            self.read_commands()
            self.advance()
            if self.phase not in _RUNNING:
                if self.clock() >= next_view:
                    current = available_devices(self.device_path)
                    if devices != current:
                        self.publish()
                        devices = current
                    next_view = self.clock() + 0.5
            self.closing.wait(0.05 if self.active or exchanges or self.phase in _RUNNING else 0.1)

    def look_only(self):
        """Another choice of lists is compared at once."""
        if self.only is None:
            return
        try:
            seen = os.stat(self.only).st_mtime_ns
        except OSError:
            seen = None
        if seen != self._only_seen:
            self._only_seen, self.refresh_requested = seen, True

    def close_store(self):
        if self.store is not None:
            self.store.close()
            self.store = None


def closing_with_horizon():
    """Horizon holds the other end of this program's input: however it ends, the program ends too."""
    closing = Event()

    def watch():
        try:
            while os.read(0, 4096):
                pass
        except OSError:
            pass
        closing.set()
        time.sleep(CLOSE_SECONDS)
        os._exit(0)  # a list read from a slow disk or node: nothing here is left half written

    Thread(target=watch, daemon=True).start()
    return closing


def serve(path, root, genesis, rpc, scan, bundle, local_roots=(), closing=None, only=None):
    from extra_corpus_compute import NativeRecoveryCompute
    from extra_corpus_miner import RetainedMinerReports
    from extra_corpus_replication import Replication
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        with _service_lock(path.with_name('state-service.lock')):
            compute = NativeRecoveryCompute(bundle, path.parent / 'compute',
                                            path.with_name('state-devices.json'))
            replication = Replication(rpc, genesis, miner=RetainedMinerReports(genesis, local_roots))
            with ThreadPoolExecutor(max_workers=1) as executor:
                service = RecoveryService(path, root, genesis, rpc, scan, compute.compute,
                                          replication=replication, executor=executor, closing=closing,
                                          local_roots=local_roots, only=only)
                try:
                    service.run()
                finally:
                    if service.active is not None:
                        service.active[-2].set()
                    service.close_store()
    except CorpusWriterBusy:
        return
