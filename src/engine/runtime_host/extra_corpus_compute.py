"""Run one Recovery centile through the installed, stock audit engine."""
from hashlib import sha256
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time

from extra_corpus_runtime import _background_priority, _read_object, _write_object
from pgn_native_contract import opencl_file_id, opencl_identity


class NativeRecoveryCompute:
    def __init__(self, bundle, scratch, availability_path):
        self.bundle = Path(bundle)
        self.scratch = Path(scratch)
        self.availability_path = Path(availability_path)
        self.active_path = self.availability_path.with_name('state-compute.json')
        # The local Recovery service owns its OS lock before constructing this adapter.
        self.active_path.unlink(missing_ok=True)

    def _active_device(self, device):
        from extra_corpus_recovery import available_devices
        return next((gpu for gpu in available_devices(self.availability_path)
                     if gpu['id'].lower() == device.lower() and gpu['idle']), None)

    def compute(self, report, index, device, should_continue):
        if not should_continue():
            raise InterruptedError('Recovery stopped before device admission')
        gpu = self._active_device(device)
        if gpu is None:
            raise InterruptedError('The selected GPU is no longer idle')
        host = self.bundle / 'network' / ('horizon-engine-host.exe' if os.name == 'nt' else 'horizon-engine-host')
        if not host.is_file():
            raise RuntimeError('The installed audit engine is missing')
        from pgn_owned import image_hash
        image_digest = image_hash(host)
        self.scratch.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix='centile-', dir=self.scratch, ignore_cleanup_errors=True) as temporary:
            work = Path(temporary)
            job = _audit_ticket(report, index)
            job_path = work / 'audit-job.json'
            _write_object(job_path, job)
            job_digest = sha256(job_path.read_bytes()).hexdigest()
            cmd = [host, '--extra-corpus', 'compute-centile', self.bundle, work, gpu['id'],
                   str(gpu['architecture'])]
            env = dict(os.environ, PGN_ENGINE_QUIET_PROGRESS='1')
            env.pop('PGN_PRIVATE_OWNER_BOOTSTRAP', None)
            _write_object(self.active_path, dict(device=gpu['id'], pid=os.getpid()), durable=False)
            try:
                self._run(cmd, env, work, gpu['id'], image_digest, job_digest, should_continue)
            except SystemExit:
                # The outcome is unknown. The service must exit with its kill-on-close Job.
                raise
            except BaseException:
                self.active_path.unlink(missing_ok=True)
                raise
            else:
                self.active_path.unlink(missing_ok=True)
            if not should_continue():
                raise InterruptedError('Recovery stopped before reading the computed centile')
            try:
                return _read_audit_result(work, job)
            except BufferError as error:
                raise ValueError('The scientific correction exceeded its retained-pair budget') from error

    def _run(self, command, environment, work, device, image_digest, job_digest, should_continue):
        from pgn_owned import GpuLease, PosixOwnedProcess, WindowsOwnedProcess
        owned = WindowsOwnedProcess if os.name == 'nt' else PosixOwnedProcess

        def reserve(name):
            try:
                return GpuLease(name).acquire(previous_timeout=0)
            except RuntimeError as error:
                raise InterruptedError('The selected GPU is reserved for other work') from error

        def check():
            if not should_continue() or self._active_device(device) is None:
                raise InterruptedError('The selected GPU is no longer idle')

        check()
        # The engine reserves the card itself, as for a ticket or an audit. Recovery only sees that it is free,
        # and holds a name of its own for the program it starts.
        reserve(device).release()
        lease = reserve('RECOVERY-' + (opencl_file_id(device) if opencl_identity(device) else device))
        process = None
        try:
            check()
            with (work / 'engine.log').open('wb') as log:
                process = owned(command, environment, lease, stdout=log)
                owner_file = work / 'engine-owner.json'
                _write_object(owner_file, dict(
                    pid=process.pid, birth=process.birth, image_sha256=image_digest,
                    configuration_sha256=job_digest,
                    wal_sequence=0, state='RECOVERY_CENTILE',
                ))
                process.commit_identity(owner_file)
                check()
                process.resume()
                code = process.poll()
                while code is None:
                    check()
                    time.sleep(.05)  # each look opens the file that Horizon replaces
                    code = process.poll()
                if code:
                    reserve(device).release()  # taken by a ticket in between: a pause, not a failure
                    raise RuntimeError(f'The audit engine exited with code {code}')
        finally:
            if process is None:
                lease.release()
            else:
                try:
                    process.close()
                except (OSError, RuntimeError, subprocess.SubprocessError) as error:
                    # The normal close releases the lease only after every Job member exits.
                    raise SystemExit('Recovery GPU worker closure was not confirmed') from error


def _audit_ticket(report, index):
    from gap_witness import centile_bounds
    from horizon_network_audits import partition_ticket
    from pgn_threshold_pointwise import MERIT_21_POLICY_ID

    lower, upper = centile_bounds(report.start, report.end, index)
    return partition_ticket(
        dict(request_id=report.identity.physical_request, slot=0, attempt=0, target_merit_q16=21 * 65536),
        dict(index=index, start=str(lower), end=str(upper)),
        retention_policy=MERIT_21_POLICY_ID,
    )


def _read_audit_result(work, ticket):
    from gap_witness import retained_gaps, trace
    from report_commitment import validate_computed_report

    folder = work / 'tickets' / ticket['ticket_id']
    start, end = int(ticket['start']), int(ticket['end'])
    result = _read_object(work / 'audit-result.json')
    report = result['report']
    if report.get('scientific_finalization_pending', False) is not False:
        raise ValueError('The audit engine requires scientific finalization')
    body = validate_computed_report(report, dict(ticket=ticket['ticket_id'], start=ticket['start'],
                                                 length=str(end - start)))
    if body['policy_sha256'] != ticket['threshold_policy']['sha256']:
        raise ValueError('The audit engine returned a different retention policy')
    gaps = (_corrected_gaps(folder, report) if result['finalized']
            else tuple(retained_gaps(folder)))
    count, _ = trace(start, end, gaps)
    if count != sum(int(value) for value in body['counts']):
        raise ValueError('The retained gaps differ from the completed audit report')
    return gaps


def _corrected_gaps(folder, corrected):
    """Apply the engine's integrity-checked correction to the original endpoint pairs."""
    from horizon_archive_repair import marker, primary_pairs
    from pgn_gap_projection import checked_pairs, project
    from pgn_session import read_session_metadata
    from pgn_threshold_policy import at_position

    configuration = read_session_metadata(folder)['configuration']
    original = _read_object(folder / 'report.json')
    correction, _ = marker(folder, configuration, original, corrected)
    pairs = set(primary_pairs(folder, configuration))
    removed = set(checked_pairs([tuple(map(int, row)) for row in correction['removed']], configuration))
    added = set(checked_pairs([tuple(map(int, row)) for row in correction['added']], configuration))
    if not removed <= pairs or added & pairs:
        raise ValueError('Scientific correction differs from the original audit pairs')
    repaired = checked_pairs((pairs - removed) | added, configuration)
    counts, best = project(repaired, configuration)
    if counts != corrected['body']['counts'] or best != corrected['body']['best']:
        raise ValueError('The corrected pairs differ from the finalized audit report')
    policy = configuration['threshold_policy']
    return tuple((lower, upper - lower) for lower, upper in repaired
                 if upper - lower >= int(at_position(policy, lower)['count_gap']))


def _follow_owner(owner, identity):
    """Linux: end with the Recovery service, closing the engine, and start once the service has recorded this program."""
    import ctypes
    import sys

    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
    if ctypes.CDLL(None, use_errno=True).prctl(1, signal.SIGTERM, 0, 0, 0) or os.getppid() != owner:  # PR_SET_PDEATHSIG
        raise SystemExit('Recovery audit child lost its owner')
    until = time.monotonic() + 10
    while not identity.is_file() and time.monotonic() < until:
        time.sleep(.01)


def child_main(arguments):
    """Run the same finalization step used by the network audit lane."""
    import argparse
    import json
    from extra_corpus_recovery import RECOVERY_ARCHITECTURES, recovery_device_architecture
    from horizon_scientific_bundle import create_engine

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('work', type=Path)
    parser.add_argument('device')
    parser.add_argument('architecture', type=int, choices=RECOVERY_ARCHITECTURES)
    parser.add_argument('--owner-pid', type=int)
    args = parser.parse_args(arguments)
    if not recovery_device_architecture(args.device, args.architecture):
        raise ValueError('Recovery requires a GPU identity matching its architecture')
    if os.name != 'nt':
        _follow_owner(args.owner_pid, args.work / 'engine-owner.json')

    owner = _read_object(args.work / 'engine-owner.json')
    raw = (args.work / 'audit-job.json').read_bytes()
    if (owner.get('pid') != os.getpid() or len(raw) > 16384
            or owner.get('configuration_sha256') != sha256(raw).hexdigest()):
        raise ValueError('Recovery audit child lacks its exact owned job')
    job = json.loads(raw)
    _background_priority()
    engine = create_engine(args.bundle, args.work, args.device, args.architecture, lambda _: None)
    try:
        finalizer = getattr(engine, 'finalize_report', None)
        if callable(finalizer):
            engine.require_report_finalization()
        result = engine.run_ticket(job, 64 * 10**12)
        if result.get('state') in ('PAUSED', 'YIELDED'):
            raise RuntimeError('The audit engine did not finish its centile')
        if callable(finalizer):
            work = dict(ticket=job['ticket_id'], start=job['start'],
                        length=str(int(job['end']) - int(job['start'])))
            result = finalizer(work, result)
        _write_object(args.work / 'audit-result.json', dict(report=result, finalized=callable(finalizer)))
    finally:
        engine.close()
    return 0
