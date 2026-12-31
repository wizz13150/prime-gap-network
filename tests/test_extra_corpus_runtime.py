"""Exercise the local full-node entry point with inert Core replies."""
from pathlib import Path
from tempfile import TemporaryDirectory
from time import perf_counter
import unittest
from unittest.mock import patch

from test_extra_corpus_chain import FixtureRpc, GENESIS, numbered_block, report
from test_extra_corpus_verification import END, HEIGHT, NUMBER, OWNER, REQUEST, START, ranges, specimen
from extra_corpus_runtime import _write_object, main, read_only, scan_local
from extra_corpus_store import CorpusStore


class CorpusRuntimeTests(unittest.TestCase):
    def setUp(self):
        scratch = self.enterContext(TemporaryDirectory())
        self.root = Path(scratch) / 'extra-corpus'
        self.root.mkdir()
        self.state = Path(scratch) / 'recovery' / 'state.json'

    def scan(self, rpc, **known):
        published = []

        def publish(state, _):
            _write_object(self.state, state)
            published.append(state)

        scan_local(self.root, GENESIS, self.state, rpc, publish, **known)
        return published[-1]

    def test_opt_out_and_light_role_do_not_read(self):
        for role, enabled in (('full_node', False), ('light_miner', True)):
            with self.subTest(role=role), patch('extra_corpus_store.CorpusStore') as store:
                self.assertEqual(main(['serve', '--role', role, '--root', str(self.root), '--genesis', GENESIS]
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
        self.assertEqual([ticket['verified'] for ticket in self.scan(rpc)['tickets']], [[], []])
        with CorpusStore(self.root, GENESIS) as store:
            for index in (0, 3, 97):
                store.write_centile(scientific.identity, index, gaps[index], lambda *_: True)
            store.write_centile(scientific.identity, 5, ((START + 1, 1500),), lambda *_: False)
        read = []
        saved = self.scan(rpc, progress=lambda *at: read.append(at))
        self.assertEqual(read[-1][0], read[-1][1])
        self.assertIsNone(saved['status'])
        original, competing = saved['tickets']
        self.assertEqual(original['id'], competing['id'])
        self.assertNotEqual(original['report'], competing['report'])
        self.assertEqual(original['verified'], [1, 4, 98])
        self.assertEqual(original['conflicts'], [6])
        self.assertFalse(original['local'])
        self.assertEqual(self.scan(rpc)['tickets'], saved['tickets'])
        self.assertEqual(competing['verified'], [])
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.load_inventory()[0], numbered_block(HEIGHT))
        rpc.mutate = lambda page: dict(page, reports=[])
        incomplete = self.scan(rpc)
        self.assertEqual(incomplete['status'], 'Scan incomplete')
        self.assertEqual(incomplete['tickets'], saved['tickets'])
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(store.load_inventory()[0], numbered_block(HEIGHT))

    def test_only_the_wanted_lists_are_kept_and_the_chain_stays_whole(self):
        """The Number Lens without the extra corpus: this person's tickets and those on screen, the latter first."""
        rows = [report(number, settled=HEIGHT, include=HEIGHT, physical=numbered_block(100 + number),
                       key=numbered_block(200 + number), a2=numbered_block(300 + number), owner=owner)
                for number, owner in ((1, '51'), (2, '52'), (3, '51'), (4, '53'), (5, '52'))]
        rpc = FixtureRpc(rows, height=HEIGHT)
        numbers = lambda only: [ticket['id'] for ticket in self.scan(rpc, only=only)['tickets']]
        everything = numbers(None)
        self.assertEqual(everything, [1, 2, 3, 4, 5])
        self.assertEqual(numbers((frozenset({'51'}), ())), [1, 3])
        self.assertEqual(numbers((frozenset({'51'}), (4,))), [1, 3, 4])
        self.assertEqual(numbers((frozenset(), ())), [])
        with CorpusStore(self.root, GENESIS) as store:
            self.assertEqual(len(store.load_inventory()[1]), 5)  # the chain itself is not cut
        asked = []

        class Replication:
            def bind(self, inventory, _):
                asked.append([kept.ticket_number for kept in inventory.reports.values()])

        self.scan(rpc, only=(frozenset({'51'}), (2,)), replication=Replication())
        self.assertEqual(asked, [[2, 3, 1]])

    def test_a_missing_or_damaged_choice_keeps_nothing(self):
        path = self.state.parent / 'only.json'
        self.assertEqual(read_only(path), (frozenset(), ()))
        path.parent.mkdir()
        _write_object(path, {'owners': ['AB', 7], 'tickets': [3, 'x', True]})
        self.assertEqual(read_only(path), (frozenset({'ab'}), (3,)))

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
