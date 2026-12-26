"""No-GPU tests of the exact audit job and Recovery's owned-child handover."""
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from test_extra_corpus_verification import END, REQUEST, START
from extra_corpus_compute import NativeRecoveryCompute, _audit_ticket, _corrected_gaps, child_main
from extra_corpus_runtime import _read_object, _write_object
from gap_witness import centile_bounds
from pgn_threshold_pointwise import MERIT_21_POLICY_ID


GPU = 'GPU-12345678-1234-1234-1234-123456789abc'
REPORT = SimpleNamespace(start=START, end=END, identity=SimpleNamespace(physical_request=REQUEST))


class GpuLeaseHeld:
    """Another program of this computer holds the card."""
    def __init__(self, device):
        code = ('import sys; from pgn_owned import GpuLease; lease = GpuLease(sys.argv[1]).acquire(); '
                'print("held", flush=True); sys.stdin.read()')
        self.process = subprocess.Popen([sys.executable, '-c', code, device], stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE)
        self.process.stdout.readline()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.process.communicate()


class RecoveryNativeTests(unittest.TestCase):
    def setUp(self):
        self.base = Path(self.enterContext(TemporaryDirectory()))
        self.compute = NativeRecoveryCompute(self.base, self.base / 'scratch',
                                             self.base / 'state-devices.json')

    def test_exact_disjoint_stock_audit_job(self):
        for index in (0, 4, 99):
            job = _audit_ticket(REPORT, index)
            self.assertEqual((int(job['start']), int(job['end'])), centile_bounds(START, END, index))
            self.assertEqual(job['schema'], 'PGN_HORIZON_ENGINE_TICKET_V1')
            self.assertIn(MERIT_21_POLICY_ID, repr(job['threshold_policy']))

    def installed_engine(self, name='horizon-engine-host'):
        image = self.base / 'network' / (name + ('.exe' if os.name == 'nt' else ''))
        image.parent.mkdir()
        image.write_bytes(b'fake owned process image')
        return patch('pgn_owned.' + ('WindowsOwnedProcess' if os.name == 'nt' else 'PosixOwnedProcess'))

    def test_the_engine_reserves_the_card_while_recovery_owns_its_program(self):
        """The card's reservation belongs to the engine: Recovery holding it would refuse its own calculation."""
        reserve = ('import sys; from pgn_owned import GpuLease; '
                   'GpuLease(sys.argv[1]).acquire(previous_timeout=0).release()')
        environment = dict(os.environ, PGN_HORIZON_HOME=str(self.base), PYTHONPATH=os.pathsep.join(sys.path))
        gpu = dict(id=GPU, architecture=86)
        with patch.dict(os.environ, environment), patch.object(self.compute, '_active_device', return_value=gpu), \
             self.installed_engine() as owned:
            process = owned.return_value
            process.pid, process.birth = 17, '42'
            process.poll.side_effect = lambda: subprocess.run([sys.executable, '-c', reserve, GPU]).returncode
            with patch('extra_corpus_compute._read_audit_result', return_value=((1, 2),)):
                self.assertEqual(self.compute.compute(REPORT, 0, GPU, lambda: True), ((1, 2),))
            owned.call_args.args[2].release()
            with GpuLeaseHeld(GPU), self.assertRaisesRegex(InterruptedError, 'reserved for other work'):
                self.compute.compute(REPORT, 0, GPU, lambda: True)

    def test_revocation_drains_job_before_clearing_marker(self):
        state = {'idle': True}
        gpu = dict(id=GPU, architecture=86)
        with patch.object(self.compute, '_active_device', side_effect=lambda _: gpu if state['idle'] else None), \
             patch('pgn_owned.GpuLease') as lease, self.installed_engine() as owned:
            process = owned.return_value
            process.pid, process.birth = 17, '42'

            def resume():
                self.assertEqual(_read_object(self.compute.active_path)['device'], GPU)
                state['idle'] = False

            def close():
                self.assertTrue(self.compute.active_path.is_file())
                self.assertEqual([call.args[0] for call in lease.call_args_list], [GPU, 'RECOVERY-' + GPU])
                lease.return_value.acquire.return_value.release.assert_called_once()  # only the check of the card

            process.resume.side_effect = resume
            process.poll.return_value = None
            process.close.side_effect = close
            with self.assertRaises(InterruptedError):
                self.compute.compute(REPORT, 0, GPU, lambda: state['idle'])
            process.close.assert_called_once()
            self.assertFalse(self.compute.active_path.exists())

    def test_child_requires_owned_configuration_and_runs_scientific_finalization(self):
        job = _audit_ticket(REPORT, 4)
        file = self.base / 'audit-job.json'
        _write_object(file, job)
        _write_object(self.base / 'engine-owner.json',
                      dict(pid=os.getpid(), configuration_sha256=sha256(file.read_bytes()).hexdigest()))
        arguments = [str(self.base), str(self.base), GPU, '86']
        if os.name != 'nt':
            arguments += ['--owner-pid', str(os.getppid())]
        with patch('horizon_scientific_bundle.create_engine') as create, \
             patch('extra_corpus_compute._background_priority'):
            engine = create.return_value
            engine.run_ticket.return_value = dict(scientific_finalization_pending=True)
            engine.finalize_report.return_value = dict(scientific_finalization_pending=False)
            self.assertEqual(child_main(arguments), 0)
            engine.run_ticket.assert_called_once_with(job, 64 * 10**12)
            engine.finalize_report.assert_called_once()
            engine.close.assert_called_once()
            result = _read_object(self.base / 'audit-result.json')
            self.assertTrue(result['finalized'])
            self.assertFalse(result['report']['scientific_finalization_pending'])
            _write_object(file, dict(job, start='1'))
            with self.assertRaisesRegex(ValueError, 'exact owned job'):
                child_main(arguments)
            create.assert_called_once()

    def test_scientific_delta_changes_the_recovered_list(self):
        from pgn_gap_projection import project

        job = _audit_ticket(REPORT, 0)
        configuration = dict(start=job['start'], end=job['end'], threshold_policy=job['threshold_policy'])
        lower = START + 1
        original = (lower, lower + 1400)
        repaired = (lower, lower + 1600)
        counts, best = project([repaired], configuration)
        corrected = dict(body=dict(counts=counts, best=best))
        delta = dict(added=[[str(n) for n in repaired]], removed=[[str(n) for n in original]])
        _write_object(self.base / 'report.json', {})
        with patch('pgn_session.read_session_metadata', return_value=dict(configuration=configuration)), \
             patch('horizon_archive_repair.marker', return_value=(delta, 'fixture')), \
             patch('horizon_archive_repair.primary_pairs', return_value=[original]):
            self.assertEqual(_corrected_gaps(self.base, corrected), ((lower, 1600),))
            delta['removed'] = [[str(n) for n in repaired]]
            with self.assertRaisesRegex(ValueError, 'original audit pairs'):
                _corrected_gaps(self.base, corrected)


if __name__ == '__main__':
    unittest.main()
