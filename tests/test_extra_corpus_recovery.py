"""Voluntary recovery exercised with disk storage, fake Core and inert compute."""
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import os
import subprocess
import sys
from threading import Event
import time
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from test_extra_corpus_verification import END, GENESIS, START, ranges, specimen
from test_extra_corpus_replication import Bench
from extra_corpus_chain import ChainReport, Inventory
from extra_corpus_recovery import RECHECK, RecoveryService, available_devices, closing_with_horizon, serve
from extra_corpus_runtime import _snapshot, _ticket_state, _write_object, main
from extra_corpus_store import CorpusStore
from extra_corpus_verification import LocalGapsUnavailable, read_reference, verify_centile
from extra_corpus_wire import decode, parse_mask
from self_reservations import native_ticket_id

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
            store.save_inventory(block, {self.report.identity: {}}, [(self.report.identity, {})])

    def verify(self, _, index, gaps):
        return verify_centile(self.reference, index, gaps)

    def coverage(self):
        with CorpusStore(self.root, GENESIS) as store:
            return store.read_coverage(self.report.identity, self.verify)

    def scan(self, publish, **_):
        coverage = self.coverage()
        publish(_snapshot([_ticket_state(self.report, {index + 1 for index in coverage.verified},
                                         {index + 1 for index in coverage.conflicts})]), self.inventory)

    def compute(self, report, index, device, should_continue):
        assert report == self.report and device == GPU and should_continue()
        self.computed.append(index)
        self.now += .25
        return GAPS[index]

    def gpu(self, idle=True):
        _write_object(self.path.with_name('state-devices.json'), dict(expires=time.time() + 8,
                      devices=[dict(id=GPU, name='Simulated', architecture=86, idle=idle)]))

    def service(self, compute=None, local_roots=()):
        service = RecoveryService(self.path, self.root, GENESIS, self.rpc, self.scan,
                                  compute or self.compute, clock=lambda: self.now, local_roots=local_roots)
        self.scan(service.scanned)
        return service

    def start(self, service, kind='all', **scope):
        self.gpu()
        service.apply_command(dict(id='start-' + kind, action='start', scope=dict(kind=kind, **scope), device=GPU))

    def network(self, service, offered):
        identity = self.report.identity
        bench = Bench([identity], GENESIS)
        source, source_store = bench.node(1, check=self.verify)
        if offered:
            source_store.saved[identity] = frozenset(offered)
            source.bind(bench.inventory, source_store)

        def retained(report, index, verify):
            if index in source_store.saved.get(report, ()) and verify(report, index, GAPS[index]):
                return GAPS[index]
            return None

        source_store.read_verified_centile = retained
        receiver, _ = bench.node(2, check=self.verify)
        wire = receiver.rpc.call

        def call(method, params=None):
            return wire(method, params) if method.startswith('pgncorpus') else self.rpc.call(method, params)

        receiver.rpc = SimpleNamespace(call=call)
        receiver.read_reference = lambda *_: self.reference
        with CorpusStore(self.root, GENESIS) as store:
            receiver.bind(self.inventory, store)
        service.replication = receiver
        return bench, source, source_store


def crash_worker(directory, stage):
    fixture = Fixture(directory)
    service = fixture.service()
    if stage == 'committed':
        fixture.network(service, ())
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


def hold_service(directory):
    folder = Path(directory)

    def run(_):
        (folder / 'ready').touch()
        deadline = time.monotonic() + 10
        while not (folder / 'release').is_file() and time.monotonic() < deadline:
            time.sleep(.025)

    with patch.object(RecoveryService, 'run', run):
        serve(folder / 'state.json', folder / 'corpus', GENESIS, None, None, folder)


def served_until_horizon_ends(directory, scan_seconds):
    folder = Path(directory)

    def scan(*_, **__):
        (folder / 'ready').touch()
        time.sleep(float(scan_seconds))

    rpc = SimpleNamespace(call=lambda *_: [])
    with patch('extra_corpus_recovery.CLOSE_SECONDS', .5):
        serve(folder / 'state.json', folder / 'corpus', GENESIS, rpc, scan, folder, closing=closing_with_horizon())


class RecoveryTests(unittest.TestCase):
    def test_the_lists_of_this_miner_are_read_once_and_never_hold_the_service(self):
        with TemporaryDirectory() as directory:
            fixture = Fixture(directory)
            miner = Path(directory) / 'miner'
            (miner / 'tickets' / native_ticket_id(fixture.report.identity.physical_request)).mkdir(parents=True)
            kept = [None if index == 7 else gaps for index, gaps in enumerate(GAPS)]
            kept[9] = ((START + 1, 1500),)
            folders, packing = [], [True]

            def lists(*_):
                if packing.pop() if packing else False:
                    raise LocalGapsUnavailable('being packed')
                return iter(kept)

            def folder(report, roots):
                folders.append(report)
                return roots[:1]

            with patch('extra_corpus_recovery.find_local_ticket_folders', side_effect=folder), \
                 patch('extra_corpus_recovery.local_centiles', side_effect=lists), \
                 patch('extra_corpus_recovery.OWN_TURN', 0):
                service = fixture.service(local_roots=(miner,))
                row = next(iter(service.rows.values()))
                self.assertEqual((service.state['ownLists'], row['sourceName'], row['verified']), (1, 'Your miner', []))
                with patch('extra_corpus_recovery.OWN_TURN', 1e-9):
                    service.read_own()  # the miner is packing this folder: it is read again later
                    self.assertEqual((service.state['ownLists'], row['source'], row['verified']), (0, None, []))
                    service.close_store()
                    fixture.scan(service.scanned)
                    self.assertEqual(service.state['ownLists'], 0)
                    fixture.now += RECHECK
                    fixture.scan(service.scanned)
                    row = next(iter(service.rows.values()))
                    self.assertEqual(service.state['ownLists'], 1)
                    service.read_own()
                self.assertTrue(0 < len(row['verified']) < 98)
                fixture.start(service)  # the card does not compute what this miner already has
                service.advance()
                self.assertEqual(fixture.computed, [])
                service.close_store()
                held = fixture.coverage().verified
                fixture.scan(service.scanned)  # a block arrives in the middle: what is committed is not read again
                row = next(iter(service.rows.values()))
                self.assertEqual(len(row['verified']), len(held))
                with patch('extra_corpus_recovery.OWN_TURN', 30):
                    service.read_own()
                self.assertEqual((len(row['verified']), row['conflicts'], row['unavailable']), (98, [10], [8]))
                self.assertEqual((service.state['ownLists'], row['source'], row['sourceName']), (0, None, ''))
                written = json.loads(fixture.path.read_text())
                self.assertEqual((written['ownLists'], len(written['tickets'][0]['verified'])), (0, 98))
                read = len(folders)
                service.close_store()
                fixture.scan(service.scanned)
                service.read_own()
                self.assertEqual((len(folders), service.state['ownLists']), (read, 0))
                self.assertEqual(next(iter(service.rows.values()))['unavailable'], [8])
                service.close_store()

    def test_the_service_ends_with_horizon_even_during_a_long_reading(self):
        for scan_seconds in ('0', '60'):
            with self.subTest(scan_seconds=scan_seconds), TemporaryDirectory() as directory:
                service = subprocess.Popen([sys.executable, __file__, '--serve', directory, scan_seconds],
                                           stdin=subprocess.PIPE)
                try:
                    until = time.monotonic() + 15
                    while not (Path(directory) / 'ready').is_file() and time.monotonic() < until:
                        time.sleep(.02)
                    time.sleep(.3)
                    self.assertIsNone(service.poll())
                    service.stdin.close()
                    self.assertEqual(service.wait(timeout=5), 0)
                finally:
                    service.kill()
                    service.wait()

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

    def test_a_start_whose_engine_ends_at_once_is_still_told(self):
        service = self.f.service()

        def compute(*_):
            raise RuntimeError('The audit engine exited with code 1')

        service.compute = compute
        self.f.start(service)
        for _ in range(100):
            service.advance()
            if service.phase == 'stopped':
                break
            time.sleep(.01)
        state = json.loads(service.path.read_text(encoding='utf-8'))
        self.assertEqual((state['phase'], state['startedCommand']), ('stopped', 'start-all'))
        self.assertIn('exited with code 1', state['workStatus'])

    def test_service_is_inert_when_disabled_or_light(self):
        for flags in (['--role', 'full_node'], ['--role', 'light_miner', '--enabled']):
            path = self.folder / 'not-created' / 'state.json'
            self.assertEqual(main(['serve', '--root', str(self.f.root), '--genesis', GENESIS,
                                   '--state', str(path), *flags]), 0)
            self.assertFalse(path.parent.exists())

    def test_a_list_of_cards_met_while_it_is_replaced_does_not_take_the_card_away(self):
        gpu = dict(id='GPU-00000000-0000-0000-0000-000000000001', name='RTX 3090', architecture=86, idle=True)
        with TemporaryDirectory() as root, patch('extra_corpus_recovery.time.monotonic', side_effect=lambda: clock[0]):
            clock, path = [100.], Path(root) / 'state-devices.json'
            _write_object(path, dict(expires=time.time() + 8, devices=[gpu]))
            self.assertEqual(available_devices(path), [gpu])
            with patch('extra_corpus_recovery._read_object', side_effect=PermissionError(13, 'replaced')):
                clock[0] += .9
                self.assertEqual(available_devices(path), [gpu])
                clock[0] += .2
                self.assertEqual(available_devices(path), [])
            _write_object(path, dict(expires=time.time() + 8, devices=[dict(gpu, idle=False)]))
            self.assertEqual(available_devices(path), [dict(gpu, idle=False)])
            _write_object(path, dict(expires=time.time() - 1, devices=[gpu]))
            self.assertEqual(available_devices(path), [])

    def test_half_from_peer_while_gpu_is_busy_each_centile_committed_once(self):
        computing, release = Event(), Event()
        writes = Counter()
        original = CorpusStore._write_centile

        def write(store, report, index, *args, **kwargs):
            result = original(store, report, index, *args, **kwargs)
            writes[index, result] += 1
            return result

        def compute(report, index, device, continue_):
            if not computing.is_set():
                computing.set()
                if not release.wait(5):
                    raise RuntimeError('Test did not release its GPU')
            self.f.gpu()  # Horizon says again and again that the card is free
            return self.f.compute(report, index, device, continue_)

        service = self.f.service(compute)
        self.addCleanup(service.close_store)
        service.executor = self.enterContext(ThreadPoolExecutor(max_workers=1))
        self.addCleanup(release.set)
        bench, source, store = self.f.network(service, range(50))

        # Delay the first response until Recovery is really executing.
        def deliver(sender, target, payload):
            if sender == 1 and decode(payload)['t'] == 'data':
                self.assertTrue(computing.is_set())
                self.assertFalse(release.is_set())
                self.assertLess(bench.now, 15)
            return [payload]

        bench.filter = deliver
        self.f.start(service)
        with patch.object(CorpusStore, '_write_centile', new=write):
            source.step(store)
            service.transfer()
            row = service.state['tickets'][0]
            self.assertEqual(row['source'], 'requested')
            self.assertEqual(row['peerCentiles'], list(range(1, 51)))
            service.advance()
            self.assertTrue(computing.wait(2))
            for _ in range(4):
                bench.now += .1
                source.step(store)
                service.transfer()
            self.assertFalse(service.active[-1].done())
            self.assertEqual(row['verified'], list(range(1, 51)))
            release.set()
            service.active[-1].result(timeout=2)
            service.advance()
            service.transfer()
            first_offer = [decode(packet['payload']) for packet in bench.inbox[1]]
            self.assertTrue(any(frame['t'] == 'offer' and parse_mask(frame['v'][0][1]) & (1 << 50)
                                for frame in first_offer))
            for _ in range(99):
                if service.active is not None:
                    service.active[-1].result(timeout=2)
                service.advance()
                service.transfer()
                if service.phase == 'complete':
                    break
        self.assertEqual(service.phase, 'complete')
        self.assertEqual(self.f.computed, list(range(50, 100)))
        self.assertEqual(writes, Counter({(i, 'saved'): 1 for i in range(100)}))

    def test_source_disappears_mid_receive_and_only_missing_centiles_resume(self):
        service = self.f.service()
        self.addCleanup(service.close_store)
        bench, source, store = self.f.network(service, range(100))
        self.f.start(service)
        source.step(store)
        service.transfer()
        source.step(store)
        service.transfer()
        received = set(service.state['tickets'][0]['verified'])
        self.assertTrue(0 < len(received) < 100)
        self.assertEqual(service.state['tickets'][0]['source'], 'receiving')
        service.advance()
        self.assertEqual(self.f.computed, [])
        bench.live.pop(1)
        bench.now = 3.1
        service.transfer()
        for _ in range(100):
            self.f.gpu()  # Horizon says again and again that the card is free
            service.advance()
            if service.phase == 'complete':
                break
        self.assertEqual(service.phase, 'complete')
        self.assertEqual(set(self.f.computed), set(range(100)) - {n - 1 for n in received})

    def test_stop_during_receive_acknowledged_and_transfer_continues(self):
        service = self.f.service()
        self.addCleanup(service.close_store)
        bench, source, store = self.f.network(service, range(100))
        self.f.start(service)
        source.step(store)
        service.transfer()
        source.step(store)
        service.commands.mkdir()
        original = CorpusStore.write_received_centile
        stopped_at = []

        def receive(db, *args, **kwargs):
            if not stopped_at:
                stopped_at.append(time.perf_counter())
                _write_object(service.commands / 'stop.json', dict(id='stop', action='stop'))
            if len(stopped_at) == 1 and service.phase == 'stopped':
                stopped_at.append(time.perf_counter())
            time.sleep(.02)
            return original(db, *args, **kwargs)

        with patch.object(CorpusStore, 'write_received_centile', new=receive):
            service.transfer()
        self.assertEqual(len(stopped_at), 2)
        stop_ms = (stopped_at[1] - stopped_at[0]) * 1000
        print(f'Stop during receive: {stop_ms:.1f} ms', flush=True)
        self.assertLess(stop_ms, 500)
        self.assertEqual(service.last_command, dict(id='stop', accepted=True))
        self.assertEqual(service.phase, 'stopped')
        for _ in range(5):
            bench.now += .1
            source.step(store)
            service.transfer()
        self.assertEqual(service.state['tickets'][0]['verified'], list(range(1, 101)))
        self.assertEqual(self.f.computed, [])

    def test_silent_source_releases_centiles_after_two_deadlines(self):
        service = self.f.service()
        self.addCleanup(service.close_store)
        bench, source, store = self.f.network(service, range(100))
        self.f.start(service)
        source.step(store)
        for now in (0, 15.1):
            bench.now = now
            service.transfer()
            service.advance()
            self.assertEqual(self.f.computed, [])
            self.assertEqual(service.state['tickets'][0]['source'], 'requested')
        bench.now = 30.2
        service.transfer()
        service.advance()
        self.assertEqual(bench.count[2, 1, 'ask'], 2)
        self.assertEqual(self.f.computed, [0])

    def test_two_service_processes_have_one_owner(self):
        worker = subprocess.Popen([sys.executable, '-B', str(Path(__file__).resolve()),
                                   '--hold', str(self.folder)])
        try:
            deadline = time.monotonic() + 5
            while not (self.folder / 'ready').is_file() and worker.poll() is None and time.monotonic() < deadline:
                time.sleep(.025)
            self.assertTrue((self.folder / 'ready').is_file())
            with patch.object(RecoveryService, 'run') as run:
                serve(self.f.path, self.f.root, GENESIS, None, None, self.folder)
                run.assert_not_called()
                (self.folder / 'release').touch()
                self.assertEqual(worker.wait(timeout=5), 0)
                serve(self.f.path, self.f.root, GENESIS, None, None, self.folder)
                run.assert_called_once()
        finally:
            if worker.poll() is None:
                worker.terminate()
                worker.wait(timeout=5)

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
                if stage == 'committed':
                    bench, _, _ = reopened.network(service, ())
                    try:
                        service.transfer()
                        advertised = [decode(packet['payload']) for packet in bench.inbox[1]]
                        self.assertTrue(any(frame['t'] == 'have' and frame['v']
                                            and parse_mask(frame['v'][0][1]) == 3 for frame in advertised))
                    finally:
                        service.close_store()
                    service.replication = None
                service.apply_command(dict(id='resume', action='resume'))
                service.advance()
                self.assertEqual(reopened.computed, [len(expected)])


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--cut':
        crash_worker(*sys.argv[2:])
    elif len(sys.argv) > 1 and sys.argv[1] == '--hold':
        hold_service(sys.argv[2])
    elif len(sys.argv) > 1 and sys.argv[1] == '--serve':
        served_until_horizon_ends(*sys.argv[2:])
    else:
        unittest.main()
