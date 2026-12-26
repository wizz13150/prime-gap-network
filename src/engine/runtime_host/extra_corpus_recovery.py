"""Voluntary, one-centile-at-a-time recovery on an opted-in full node."""
from contextlib import contextmanager
from datetime import date
import math
import os
from pathlib import Path
import re
import sqlite3
import time

from extra_corpus_runtime import _read_object, _snapshot, _write_object
from extra_corpus_store import CorpusDriveUnavailable, CorpusStore, CorpusWriterBusy
from extra_corpus_verification import centile_fingerprints, read_reference


_RUNNING = ('running', 'resumed')
_CENTILES = frozenset(range(1, 101))
_GPU_ID = re.compile(r'GPU-[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}', re.I)
_COMMAND_ID = re.compile(r'[A-Za-z0-9-]{1,100}')
_PEER_PENDING = frozenset(('available', 'requested', 'receiving'))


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
    if (not isinstance(device, str) or not _GPU_ID.fullmatch(device)
            or not isinstance(reports, list)
            or any(not isinstance(key, list) or len(key) != 3
                   or any(not isinstance(part, str) for part in key) for key in reports)
            or (seconds is not None and
                (type(seconds) not in (int, float) or not math.isfinite(seconds) or seconds < 0))):
        return None
    return job


def _holes(row):
    source = row.get('source')
    if row.get('local') is True or (isinstance(source, str) and source.lower() in _PEER_PENDING):
        return []
    return sorted(_CENTILES.difference(row['verified'], row['conflicts'], row['unavailable']))


def _selection(rows, kind, first, last):
    chosen = []
    for key, row in rows.items():
        if not _holes(row):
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


def available_devices(path):
    data = _optional_object(path) or {}
    expires, devices = data.get('expires'), data.get('devices')
    now = time.time()
    if (type(expires) not in (int, float) or not now < expires <= now + 10
            or not isinstance(devices, list) or len(devices) > 32):
        return []
    valid = {}
    for gpu in devices:
        if (isinstance(gpu, dict) and isinstance(gpu.get('id'), str) and _GPU_ID.fullmatch(gpu['id'])
                and type(gpu.get('architecture')) is int and gpu['architecture'] in (86, 89, 120)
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


class RecoveryService:
    def __init__(self, path, root, genesis, rpc, scan, compute, *, clock=time.monotonic):
        self.path, self.root, self.genesis = Path(path), Path(root), genesis
        self.rpc, self.scan, self.compute, self.clock = rpc, scan, compute, clock
        self.job_path = self.path.with_name('state-job.json')
        self.device_path = self.path.with_name('state-devices.json')
        self.rate_path = self.path.with_name('state-rates.json')
        self.commands = self.path.with_name(self.path.stem + '.commands')
        self.state = _optional_object(self.path) or _snapshot(None)
        self.job = _saved_job(self.job_path)
        self.rates = {device: millis for device, millis in (_optional_object(self.rate_path) or {}).items()
                      if _GPU_ID.fullmatch(device) and type(millis) is int and millis > 0}
        self.inventory = None
        self.rows = {}
        self.reports = {}
        self.phase = 'complete' if self.job and self.job.get('complete') else 'stopped' if self.job else 'idle'
        self.work = None
        self.message = None
        self.last_command = None
        self.reference_key = self.reference = None
        self.queue = iter(())
        self.started_at = None
        self.refresh_requested = True

    def publish(self):
        devices = available_devices(self.device_path)
        device = self.job['device'] if self.job and self.phase != 'complete' else None
        estimate_gpu = device or next((gpu['id'] for gpu in devices if gpu['idle']), None)
        estimate = self.rates.get(estimate_gpu.lower()) if estimate_gpu else None
        state = dict(self.state, phase=self.phase, work=self.work, workStatus=self.message,
                     device=device, devices=devices, lastCommand=self.last_command,
                     canStart=self.inventory is not None,
                     measuredHundredthTime=estimate, measuredHundredthTimeByDevice=self.rates)
        _write_object(self.path, state, durable=False)

    def scanned(self, state, inventory):
        self.state, self.inventory = state, inventory
        self.rows = {_key(row): row for row in state['tickets'] or ()}
        self.reports = {(identity.physical_request, identity.owner, identity.a2): report
                        for identity, report in inventory.reports.items()} if inventory else {}
        self.reference_key = self.reference = None
        if self.phase in _RUNNING:
            if inventory is None:
                self.stop('Scan incomplete')
            else:
                self.configure_queue()
        self.publish()

    def save_job(self):
        _write_object(self.job_path, self.job)

    def configure_queue(self):
        self.queue = ((key, index) for key in map(tuple, self.job['reports']) if key in self.rows
                      for index in _holes(self.rows[key]))

    def stop(self, message):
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
                if device is not None and (not isinstance(device, str) or not _GPU_ID.fullmatch(device)):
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
            if not _COMMAND_ID.fullmatch(path.stem) or path.stat().st_size > 4096:
                continue
            command = _optional_object(path)
            if command and command.get('id') == path.stem and command.get('action') == 'stop':
                return True
        return False

    def should_continue(self):
        return (self.phase in _RUNNING and self._active_device() and not self.stop_requested()
                and (self.job['remaining'] is None
                     or self.clock() - self.started_at < self.job['remaining']))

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
        if self.phase not in _RUNNING or self.stop_requested():
            return
        if self.job['remaining'] is not None and self.clock() - self.started_at >= self.job['remaining']:
            self._finish()
        else:
            self.stop('Recovery paused for mining or GPU unavailable')

    def _update_row(self, row, index, result):
        field = {'saved': 'verified', 'present': 'verified', 'conflict': 'conflicts',
                 'invalid': 'conflicts', 'unavailable': 'unavailable'}[result]
        row[field] = sorted(set(row[field]) | {index})
        if field == 'verified':
            row['unavailable'] = [other for other in row['unavailable'] if other != index]
            row['local'] = len(row['verified']) == 100

    def advance(self):
        if not self.should_continue():
            self.interrupted()
            return
        for key, index in self.queue:
            row = self.rows[key]
            if index not in _holes(row):
                continue
            break
        else:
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
            self.message = 'Verification unavailable'
            self.publish()
            return

        expected = self.reference.deposit.data[(index - 1) * 32:index * 32].hex()
        self.work = dict(ticket=row['id'], number=str(row['id']), report=row['report'],
                         current=index, step='compute', expected=expected)
        self.publish()
        began = self.clock()
        try:
            gaps = self.compute(report, index - 1, self.job['device'], self.should_continue)
        except InterruptedError:
            self.interrupted()
            return
        except (OSError, RuntimeError, ValueError) as error:
            self.stop('Recovery engine unavailable: ' + str(error)[:200])
            return
        if not self.should_continue():
            self.interrupted()
            return

        self.work['step'] = 'check'
        expected, calculated = centile_fingerprints(self.reference, index - 1, gaps)
        self.work.update(expected=expected, calculated=calculated)
        self.publish()
        if not self.should_continue():
            self.interrupted()
            return

        valid = None if expected is None else calculated == expected
        self.work['step'] = 'saveAndShare'
        binding = _optional_object(self.path.with_name('corpus-binding.json'))
        try:
            if binding is None:
                raise CorpusDriveUnavailable('Corpus drive unavailable')
            with CorpusStore(self.root, self.genesis, create=False, expected_binding=binding) as store:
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
            elapsed = max(1, round(1000 * (self.clock() - began)))
            device = self.job['device'].lower()
            prior = self.rates.get(device, elapsed)
            self.rates[device] = round(0.75 * prior + 0.25 * elapsed)
            _write_object(self.rate_path, self.rates)
        else:
            self.message = 'Fingerprint mismatch'
        self.charge_time()
        self.publish()

    def run(self):
        self.publish()
        next_scan = self.clock()
        next_view = self.clock()
        devices = None
        while True:
            if self.refresh_requested or (self.phase not in _RUNNING and self.clock() >= next_scan):
                self.refresh_requested = False
                self.state['refreshStep'] = 'Comparing lists'
                self.publish()
                try:
                    self.scan(self.scanned)
                finally:
                    if self.state.get('refreshStep'):
                        self.state['refreshStep'] = ''
                        self.publish()
                next_scan = self.clock() + 60
            self.read_commands()
            if self.phase in _RUNNING:
                self.advance()
            else:
                if self.clock() >= next_view:
                    current = available_devices(self.device_path)
                    if devices != current:
                        self.publish()
                        devices = current
                    next_view = self.clock() + 0.5
                time.sleep(0.1)


def serve(path, root, genesis, rpc, scan, bundle):
    from extra_corpus_compute import NativeRecoveryCompute
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        with _service_lock(path.with_name('state-service.lock')):
            compute = NativeRecoveryCompute(bundle, path.parent / 'compute',
                                            path.with_name('state-devices.json'))
            RecoveryService(path, root, genesis, rpc, scan, compute.compute).run()
    except CorpusWriterBusy:
        return
