"""Voluntary recovery exercised with disk storage, fake Core and inert compute."""
from pathlib import Path
import os
import subprocess
import sys
import time
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from test_extra_corpus_verification import END, GENESIS, START, ranges, specimen
from extra_corpus_chain import ChainReport, Inventory
from extra_corpus_recovery import RecoveryService
from extra_corpus_runtime import _snapshot, _ticket_state, _write_object, main
from extra_corpus_store import CorpusStore
from extra_corpus_verification import read_reference, verify_centile

GPU = 'GPU-12345678-1234-1234-1234-123456789abc'
GAPS = ranges([(START + 1, 1500)])


class Fixture:
    def __init__(self, path):
        self.path = Path(path) / 'state.json'
        self.root = self.path.with_name('corpus')
        self.root.mkdir(exist_ok=True)
        science, self.rpc = specimen(GAPS)
        block, height = science.inclusion_block, science.inclusion_height
        self.report = ChainReport(science.identity, START, END, block, height, 4103,
                                  {'audit_date': '2026-12-25'})
        self.inventory = Inventory(block, height, {science.identity: self.report}, ())
        self.reference = read_reference(self.rpc, self.report)
        self.computed = []
        self.now = 0.0
        self.gpu()
        with CorpusStore(self.root, GENESIS) as store:
            _write_object(self.path.with_name('corpus-binding.json'), store.binding)

    def verify(self, _, index, gaps):
        return verify_centile(self.reference, index, gaps)

    def coverage(self):
        with CorpusStore(self.root, GENESIS) as store:
            return store.read_coverage(self.report.identity, self.verify)

    def scan(self, publish):
        publish(_snapshot([_ticket_state(self.report, self.coverage(), set())]), self.inventory)

    def compute(self, report, index, device, should_continue):
        assert report == self.report and device == GPU and should_continue()
        self.computed.append(index)
        self.now += .25
        return GAPS[index]

    def gpu(self, idle=True):
        _write_object(self.path.with_name('state-devices.json'), dict(expires=time.time() + 8,
                      devices=[dict(id=GPU, name='Simulated', architecture=86, idle=idle)]))

    def service(self, compute=None):
        service = RecoveryService(self.path, self.root, GENESIS, self.rpc, self.scan,
                                  compute or self.compute, clock=lambda: self.now)
        self.scan(service.scanned)
        return service

    def start(self, service, kind='all', **scope):
        self.gpu()
        service.apply_command(dict(id='start-' + kind, action='start', scope=dict(kind=kind, **scope), device=GPU))


def crash_worker(directory, stage):
    fixture = Fixture(directory)
    service = fixture.service()
    fixture.start(service)
    service.advance()
    assert fixture.coverage().verified == {0}
    original_publish = service.publish
    original_write = CorpusStore.write_centile

    def cut(*_):
        os._exit(93)

    def publish():
        if (service.work or {}).get('step') == stage:
            cut()
        original_publish()

    def write(store, report, index, gaps, verify, **kwargs):
        if stage == 'transaction':
            kwargs['check_tip'] = cut
        result = original_write(store, report, index, gaps, verify, **kwargs)
        if stage == 'committed':
            cut()
        return result

    service.publish = publish
    service.reference_key = None
    with patch('extra_corpus_recovery.read_reference', side_effect=cut if stage == 'reference' else
               lambda rpc, report: fixture.reference), patch.object(CorpusStore, 'write_centile', new=write):
        service.advance()
    raise AssertionError('The requested cut was not reached')


class RecoveryTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(TemporaryDirectory()))
        self.f = Fixture(self.folder)

    def test_exact_holes_resume_and_measured_time(self):
        with CorpusStore(self.f.root, GENESIS) as store:
            for index in (0, 3, 97):
                self.assertEqual(store.write_centile(self.f.report.identity, index, GAPS[index], self.f.verify), 'saved')
        service = self.f.service()
        self.f.start(service, 'zone', start='4103', end='4103')
        service.advance()
        self.assertEqual(self.f.computed, [1])
        self.assertEqual(self.f.coverage().verified, {0, 1, 3, 97})
        self.assertEqual(service.rates[GPU.lower()], 250)
        resumed = self.f.service()
        self.assertEqual(resumed.phase, 'stopped')
        resumed.apply_command(dict(id='resume', action='resume'))
        resumed.advance()
        self.assertEqual(self.f.computed, [1, 2])

    def test_reference_unavailable_does_not_compute(self):
        service = self.f.service()
        self.f.start(service)
        with patch('extra_corpus_recovery.read_reference', return_value=None):
            service.advance()
        self.assertEqual(service.message, 'Verification unavailable')
        self.assertEqual(service.state['tickets'][0]['unavailable'], list(range(1, 101)))
        self.assertEqual(self.f.computed, [])
        self.assertEqual(self.f.coverage().verified, set())

    def test_mismatch_preserves_committed_coverage(self):
        with CorpusStore(self.f.root, GENESIS) as store:
            self.assertEqual(store.write_centile(self.f.report.identity, 1, (), self.f.verify), 'saved')
        service = self.f.service(lambda report, index, device, continue_: ())
        self.f.start(service)
        service.advance()
        self.assertEqual(self.f.coverage().verified, {1})
        self.assertEqual(self.f.coverage().conflicts, {0})
        self.assertEqual(service.message, 'Fingerprint mismatch')
        self.assertNotEqual(service.work['expected'], service.work['calculated'])

    def test_stop_and_mining_revoke_during_compute(self):
        for stop_action in (False, True):
            with self.subTest(stop_action=stop_action):
                self.f.gpu()
                def compute(report, index, device, should_continue):
                    self.assertTrue(should_continue())
                    if stop_action:
                        service.commands.mkdir(exist_ok=True)
                        _write_object(service.commands / 'stop.json', dict(id='stop', action='stop'))
                    else:
                        self.f.gpu(False)
                    self.assertFalse(should_continue())
                    raise InterruptedError()
                service = self.f.service(compute)
                if service.job:
                    service.apply_command(dict(id='resume', action='resume'))
                else:
                    self.f.start(service)
                service.advance()
                service.read_commands()
                self.assertEqual(service.phase, 'stopped')
                self.assertEqual(self.f.coverage().verified, set())

    def test_chain_change_between_check_and_commit_rolls_back(self):
        service = self.f.service()
        self.f.start(service)
        do_publish = service.publish
        def publish():
            if service.work and service.work['step'] == 'check':
                self.f.rpc.active_hash = 'ae' * 32
            do_publish()
        service.publish = publish
        service.advance()
        self.assertEqual(self.f.coverage().verified, set())
        self.assertTrue(service.refresh_requested)
        self.assertEqual(service.message, 'Verification unavailable')

    def test_scope_and_duration(self):
        service = self.f.service()
        with self.assertRaisesRegex(ValueError, 'No recoverable'):
            self.f.start(service, 'dates', start='2026-12-24', end='2026-12-24')
        self.f.start(service, 'dates', start='2026-12-25', end='2026-12-25')
        service.advance()
        service.stop('Recovery stopped')
        self.f.start(service, 'count', count=1)
        self.assertEqual(len(service.job['reports']), 1)
        service.stop('Recovery stopped')
        self.f.start(service, 'duration', seconds=1)
        for _ in range(5):
            service.advance()
        self.assertEqual(service.phase, 'complete')
        self.assertEqual(self.f.coverage().verified, set(range(4)))

    def test_service_is_inert_when_disabled_or_light(self):
        for flags in (['--role', 'full_node'], ['--role', 'light_miner', '--enabled']):
            path = self.folder / 'not-created' / 'state.json'
            self.assertEqual(main(['serve', '--root', str(self.f.root), '--genesis', GENESIS,
                                   '--state', str(path), *flags]), 0)
            self.assertFalse(path.parent.exists())

    def test_process_cut_at_every_durable_boundary(self):
        for stage in ('reference', 'compute', 'check', 'transaction', 'committed'):
            with self.subTest(stage=stage):
                folder = self.folder / stage
                folder.mkdir()
                log = folder / 'cut.log'
                with log.open('wb') as output:
                    process = subprocess.run([sys.executable, '-B', str(Path(__file__).resolve()), '--cut',
                                              str(folder), stage], timeout=60, stdout=output,
                                             stderr=subprocess.STDOUT)
                self.assertEqual(process.returncode, 93, log.read_text(errors='replace'))
                reopened = Fixture(folder)
                expected = {0, 1} if stage == 'committed' else {0}
                self.assertEqual(reopened.coverage().verified, expected)
                service = reopened.service()
                self.assertEqual(service.phase, 'stopped')
                service.apply_command(dict(id='resume', action='resume'))
                service.advance()
                self.assertEqual(reopened.computed, [len(expected)])


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--cut':
        crash_worker(*sys.argv[2:])
    else:
        unittest.main()
