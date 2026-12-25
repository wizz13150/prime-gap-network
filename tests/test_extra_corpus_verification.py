"""Local A2 verifier and retained-index/archive import acceptance tests."""

from contextlib import closing
from dataclasses import replace
import gzip
from hashlib import sha256
import json
from pathlib import Path
import sqlite3
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / name) for name in ('src/engine/gold', 'src/engine/runtime_host', 'src/protocol')]

from autonomous_audits import prepare_report, template_reports
from extra_corpus_store import CorpusStore, ReportIdentity
from extra_corpus_verification import (find_local_ticket_folders, local_centiles, local_ticket_roots,
                                       read_reference, verify_centile)
from gap_witness import INDEX, centile_bounds, trace
from gold_chain_rules import rules_for
from horizon_gold_proof import push
import horizon_ticket_archive as archive
from payable_gaps import encode_payable_gaps
from pgn_retention_rule import minimum_gap
from self_reservations import SelfReservation, native_ticket_id
import witness_curve as curve


GENESIS = '551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd'
OWNER, REQUEST, PARENT, BLOCK = '51', '33' * 32, '88' * 32, '99' * 32
HEIGHT, NUMBER, ISSUED = 41, 179, 1798040000
START, END = 150414500000000000000, 150414750000000000000
DUMMY_SIGNATURE = 'YQ=='


def ranges(rows):
    result = []
    for index in range(100):
        lo, hi = centile_bounds(START, END, index)
        result.append(tuple(pair for pair in rows if lo <= pair[0] < hi))
    return result


class LocalCore:
    def __init__(self, block):
        self.block = block
        self.active_hash = block['hash']

    def call(self, method, parameters):
        if method == 'getblockhash' and parameters == [HEIGHT]:
            return self.active_hash
        if method == 'getblock' and parameters == [self.block['hash'], 2]:
            return self.block
        raise AssertionError((method, parameters))


def specimen(rows, *, generation='ab' * 16, block_hash=BLOCK, paid=False):
    rules = rules_for(GENESIS)
    lease = SelfReservation(GENESIS, OWNER, NUMBER, REQUEST, ISSUED + 3600, generation, DUMMY_SIGNATURE)
    samples = [trace(*centile_bounds(START, END, index), gaps) for index, gaps in enumerate(rows)]
    scripted = encode_payable_gaps(START, END, rows[0][:1]) if paid else b''
    sign = lambda *_: DUMMY_SIGNATURE
    accepts_signature = lambda actor, signature, _: actor == OWNER and signature == DUMMY_SIGNATURE
    sent = prepare_report(curve, rules, HEIGHT, lease, 0, sha256(bytes.fromhex(generation)).hexdigest(),
                          samples, sign, parent=PARENT, gaps=scripted)
    claim, batch, scripts = template_reports(curve, rules, HEIGHT, GENESIS, PARENT, (sent,),
                                             accepts_signature, lambda *_: True)
    from autonomous_deposit import Deposit
    written = Deposit.read(GENESIS, sent.script, curve, accepts_signature)
    identity = ReportIdentity(GENESIS, REQUEST, OWNER, written.report.identity[::-1].hex())
    batch_script = b'\x6a' + push(b'PGN-GOLD-AUDIT-REPORTS-1') + push(bytes.fromhex(batch))
    outputs = [dict(value=0, scriptPubKey={'hex': raw.hex()}) for raw in (bytes.fromhex(claim), batch_script, *scripts)]
    report = SimpleNamespace(identity=identity, start=START, end=END, inclusion_block=block_hash,
                             inclusion_height=HEIGHT, ticket_number=NUMBER + 1)
    rpc = LocalCore(dict(height=HEIGHT, hash=block_hash, previousblockhash=PARENT,
                         time=ISSUED + 10, tx=[dict(vout=outputs)]))
    return report, rpc


class CentileVerification(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        seam = centile_bounds(START, END, 4)[1]
        dense = centile_bounds(START, END, 7)[0]
        cls.pairs = sorted([(START + 1, 1500), (seam - 1, 1500), (seam + 1, 1600),
                            *((dense + 1 + 2000 * i, 1200 + 2 * (i % 6)) for i in range(125))])
        cls.rows = ranges(cls.pairs)
        cls.report, cls.rpc = specimen(cls.rows)
        cls.reference = read_reference(cls.rpc, cls.report)
        if cls.reference is None:
            raise AssertionError('The fixture has no authenticated reference')

    def test_all_100_before_and_after_compaction(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp) / 'worker-3'
            ticket = native_ticket_id(REQUEST)
            folder = root / 'tickets' / ticket
            folder.mkdir(parents=True)
            start, end = str(START), str(END)
            cfg = dict(ticket_id=ticket, start=start, end=end, threshold_policy={'sha256': 'ad' * 32})
            computed = dict(schema='PGN_HORIZON_COMPUTED_REPORT_V1', ticket_id=ticket, start=start, end=end,
                            positions=str(END - START), policy_sha256='ad' * 32, counts=[str(len(g)) for g in self.rows],
                            best=[])
            report = dict(body=computed, sha256=sha256(archive.canonical(computed)).hexdigest(), network_accepted=False)
            frame = dict(ticket_id=ticket, start=start, end=end, positions=computed['positions'], phase='Report ready',
                         scopes={'ticket': {'statistics': {'count_total': str(len(self.pairs))}}})
            meta = dict(schema='PGN68_DURABLE_SESSION_V1', session_id='fixture', state='COMPLETE', configuration=cfg)
            (folder / 'session.json').write_bytes(archive.canonical(meta))
            (folder / 'report.json').write_bytes(archive.canonical(report))
            with closing(sqlite3.connect(folder / INDEX)) as db, db:
                db.execute('CREATE TABLE meta(k TEXT PRIMARY KEY, v TEXT)')
                db.execute('INSERT INTO meta VALUES (\'binding\', ?)',
                           (json.dumps(dict(session_id='fixture', configuration_hash=sha256(archive.canonical(cfg)).hexdigest())),))
                db.execute('CREATE TABLE gaps(lo BLOB PRIMARY KEY,hi BLOB,gap INTEGER,seq INTEGER,bin INTEGER,'
                           'visible INTEGER,count_ok INTEGER,detail_ok INTEGER)')
                flagged = [(prime, gap, 1, 1) for prime, gap in self.pairs]
                flagged += [(START + 2001, 1200, 0, 1), (START + 4001, 1200, 1, 0)]
                db.executemany('INSERT INTO gaps VALUES(?,?,?,?,?,?,?,1)', [
                    (prime.to_bytes(16, 'big'), (prime + gap).to_bytes(16, 'big'), gap, seq, 0, visible, counted)
                    for seq, (prime, gap, visible, counted) in enumerate(flagged)])
            discovered = local_ticket_roots([Path(tmp)])
            self.assertEqual(list(find_local_ticket_folders(self.report, discovered)), [folder])
            self.assertEqual(list(local_centiles(folder, START, END)), self.rows)
            original_index = (folder / INDEX).read_bytes()
            with patch('horizon_status_stream.ticket_frame', return_value=frame):
                self.assertTrue(archive.compact(folder)['compacted'])
            self.assertFalse((folder / INDEX).exists())
            self.assertEqual(list(find_local_ticket_folders(self.report, discovered)), [folder])
            after = list(local_centiles(folder, START, END))
            self.assertEqual(after, self.rows)
            self.assertEqual([verify_centile(self.reference, i, gaps) for i, gaps in enumerate(after)], [True] * 100)
            self.assertTrue((folder / 'scientific-gaps.jsonl.gz').is_file())
            compacted = folder / archive.ARCHIVE_NAME
            old = archive.load(folder)
            del old['scientific_gap_archive']
            legacy = gzip.compress(archive.canonical(old), mtime=0)
            compacted.write_bytes(legacy)
            marker = dict(schema=archive.SCHEMA, ticket_id=ticket, archive=archive.ARCHIVE_NAME,
                          sha256=sha256(legacy).hexdigest())
            (folder / 'session.json').write_bytes(archive.canonical(marker))
            (folder / INDEX).write_bytes(original_index)
            self.assertFalse(archive.compact(folder)['compacted'])
            self.assertEqual((folder / INDEX).read_bytes(), original_index)

    def test_empty_centile_is_verified(self):
        self.assertTrue(verify_centile(self.reference, 1, ()))
        self.assertFalse(verify_centile(self.reference, 0, ()))

    def test_seam_belongs_to_lower_prime(self):
        self.assertTrue(verify_centile(self.reference, 4, self.rows[4]))
        self.assertTrue(verify_centile(self.reference, 5, self.rows[5]))
        self.assertFalse(verify_centile(self.reference, 5, self.rows[4]))

    def test_same_count_with_modified_position_is_false(self):
        prime, gap = self.rows[0][0]
        self.assertFalse(verify_centile(self.reference, 0, ((prime + 2, gap),)))

    def test_duplicate_unordered_and_foreign_positions_are_false(self):
        gaps = self.rows[7]
        for invalid in (gaps[:1] * 2, gaps[::-1], self.rows[0]):
            with self.subTest(invalid=invalid[:2]):
                self.assertFalse(verify_centile(self.reference, 7, invalid))

    def test_complete_list_can_exceed_top_100(self):
        self.assertEqual(len(self.rows[7]), 125)
        self.assertTrue(verify_centile(self.reference, 7, self.rows[7]))
        self.assertFalse(verify_centile(self.reference, 7, self.rows[7][:100]))

    def test_both_deposit_formats_under_their_rules(self):
        self.assertEqual(len(self.reference.deposit.data), 3200)
        active = replace(rules_for(GENESIS), payable_gaps_from=ISSUED)
        with patch('gold_chain_rules.RULE_TABLE', ((GENESIS, active),)):
            current, rpc = specimen(self.rows, paid=True)
            reference = read_reference(rpc, current)
            self.assertIsNotNone(reference)
            self.assertGreater(len(reference.deposit.data), 3200)
            self.assertTrue(verify_centile(reference, 0, self.rows[0]))
        self.assertIsNone(read_reference(rpc, current))

    def test_prior_generation_requires_its_own_reference(self):
        previous, older_core = specimen(self.rows, generation='aa' * 16, block_hash='77' * 32)
        self.assertEqual(previous.identity.physical_request, self.report.identity.physical_request)
        self.assertNotEqual(previous.identity.a2, self.report.identity.a2)
        older = read_reference(older_core, previous)
        self.assertTrue(verify_centile(older, 0, self.rows[0]))
        unrelated = SimpleNamespace(**vars(previous))
        unrelated.identity = self.report.identity
        self.assertIsNone(verify_centile(read_reference(older_core, unrelated), 0, self.rows[0]))
        older_core.active_hash = '22' * 32
        self.assertIsNone(read_reference(older_core, previous))

    def test_counts_by_size_are_derived_from_exact_pairs(self):
        with TemporaryDirectory() as tmp, CorpusStore(Path(tmp), GENESIS) as store:
            verify = lambda _, index, gaps: verify_centile(self.reference, index, gaps)
            for index, gaps in enumerate(self.rows):
                store.write_centile(self.report.identity, index, gaps, verify)
            actual = store.counts_by_size(self.report.identity, verify)
            expected = {size: sum(gap == size for _, gap in self.pairs) for size in {gap for _, gap in self.pairs}}
            self.assertEqual(dict(actual), expected)
            self.assertEqual(sum(actual.values()), len(self.pairs))

    def test_excluded_legacy_pairs_are_never_stored_as_science(self):
        prime = START + 1
        below = ((prime, minimum_gap(prime, '21') - 2),)
        with patch('extra_corpus_verification.retained_gaps', return_value=below):
            self.assertIsNone(next(local_centiles(Path('.'), START, END)))
        self.assertFalse(verify_centile(self.reference, 0, below))


if __name__ == '__main__':
    unittest.main()
