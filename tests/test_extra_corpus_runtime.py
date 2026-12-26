"""Exercise the local full-node entry point with inert Core replies."""
from pathlib import Path
from tempfile import TemporaryDirectory
from time import perf_counter
import unittest
from unittest.mock import patch

from test_extra_corpus_chain import FixtureRpc, GENESIS, numbered_block, report
from test_extra_corpus_verification import END, HEIGHT, NUMBER, OWNER, REQUEST, START, ranges, specimen
from extra_corpus_runtime import main, scan_local
from extra_corpus_store import CorpusStore


class CorpusRuntimeTests(unittest.TestCase):
    def setUp(self):
        scratch = self.enterContext(TemporaryDirectory())
        self.root = Path(scratch) / 'extra-corpus'
        self.root.mkdir()
        self.state = Path(scratch) / 'recovery' / 'state.json'

    def scan(self, rpc, *sources):
        return scan_local('full_node', True, self.root, GENESIS, self.state, rpc, sources)

    def test_opt_out_and_light_role_do_not_read(self):
        for role, enabled in (('full_node', False), ('light_miner', True)):
            with self.subTest(role=role), patch('extra_corpus_store.CorpusStore') as store:
                self.assertIsNone(scan_local(role, enabled, None, GENESIS, None, None))
                for action in ('scan', 'watch'):
                    self.assertEqual(main([action, '--role', role, '--root', str(self.root), '--genesis', GENESIS]
                                          + (['--enabled'] if enabled else [])), 0)
                store.assert_not_called()
        self.assertFalse(self.state.parent.exists())
        self.assertEqual(list(self.root.iterdir()), [])

    def test_reference_to_committed_non_contiguous_coverage_then_incomplete_scan(self):
        gaps = ranges([(START + 1, 1500)])
        scientific, witness_rpc = specimen(gaps, block_hash=numbered_block(HEIGHT))
        row = report(NUMBER, settled=HEIGHT, include=HEIGHT, physical=REQUEST,
                     a2=scientific.identity.a2, owner=OWNER)
        row[2].update(start=str(START), end=str(END))
        rival = report(NUMBER, settled=HEIGHT, include=HEIGHT, physical=REQUEST,
                       key=numbered_block(10), owner='52')
        rival[2].update(start=str(START), end=str(END))

        class Core(FixtureRpc):
            def call(self, method, params):
                if method == 'getblock' and params[-1] == 2:
                    return witness_rpc.call(method, params)
                return super().call(method, params)

        rpc = Core([row, rival], height=HEIGHT)
        local = [gaps[index] if index in (0, 3, 97) else None for index in range(100)]
        original_source = lambda report, _roots: (self.root,) if report.identity == scientific.identity else ()
        with patch('extra_corpus_verification.find_local_ticket_folders', side_effect=original_source), \
             patch('extra_corpus_verification.local_centiles', return_value=iter(local)):
            saved = self.scan(rpc, self.root)
        self.assertIsNone(saved['status'])
        original, competing = saved['tickets']
        self.assertEqual(original['id'], competing['id'])
        self.assertNotEqual(original['report'], competing['report'])
        self.assertEqual(original['verified'], [1, 4, 98])
        self.assertFalse(original['local'])
        self.assertEqual(competing['verified'], [])
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.load_inventory()[0], numbered_block(HEIGHT))
        rpc.mutate = lambda page: dict(page, reports=[])
        incomplete = self.scan(rpc)
        self.assertEqual(incomplete['status'], 'Scan incomplete')
        self.assertEqual(incomplete['tickets'], saved['tickets'])
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.load_inventory()[0], numbered_block(HEIGHT))

    def test_disconnected_and_replaced_drive_preserve_last_snapshot(self):
        rpc = FixtureRpc([report(1)])
        complete = self.scan(rpc)
        moved = self.root.with_name('offline')
        self.root.rename(moved)
        self.assertEqual(self.scan(rpc)['status'], 'Corpus drive unavailable')
        self.assertFalse(self.root.exists())
        self.root.mkdir()
        unavailable = self.scan(rpc)
        self.assertEqual(unavailable['status'], 'Corpus drive unavailable')
        self.assertEqual(unavailable['tickets'], complete['tickets'])
        self.assertEqual(list(self.root.iterdir()), [])

    def test_inventory_20000_through_store_and_atomic_json(self):
        rpc = FixtureRpc([report(number) for number in range(1, 20_001)])
        started = perf_counter()
        state = self.scan(rpc)
        elapsed = perf_counter() - started
        self.assertIsNone(state['status'])
        self.assertEqual(len(state['tickets']), 20_000)
        self.assertFalse(any(ticket['local'] for ticket in state['tickets']))
        self.assertGreater(state['freeBytes'], 0)
        self.assertTrue(self.state.is_file())
        print(f'Local pipeline: {len(state["tickets"])} tickets, SQLite and {self.state.stat().st_size} JSON bytes in {elapsed:.3f} s')
