"""Synthetic public H21 cohort. Only the canonical H22 child decides."""
from contextlib import closing
import json
from dataclasses import replace
from pathlib import Path
import sqlite3
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_expired_self_reports as f

NUMBERS = (26, 70, 101, 75, 50, 91)
TARGETS = (26, 70, 91)
TIP = '88' * 32
CLIENT = '0014' + '99' * 20


class Peer(f.Gateway):
    def __init__(self, path, tip, now, root=None):
        self.now = now
        super().__init__(str(path), lambda: self.now)
        self.tip = tip
        if root:
            self.roots[f.BLOCK] = root
        self.window = [*TARGETS, 103]
        self.light_door = f.LightDoor(clock=lambda: self.now)
        self.service.store.rng = type('First', (), {'choice': staticmethod(min)})()

    def _head(self):
        return dict(ready=True, genesis=f.CHAIN, head_hash=self.tip, head_height=21 if self.tip == f.PARENT else 440)

    def _call(self, method, args):
        if method == 'getblockhash':
            assert args == [22]
            return f.FORK if self.tip == f.FORK else f.BLOCK
        if method == 'getblockheader':
            assert args == [f.PARENT]
            return dict(hash=f.PARENT, height=21, confirmations=1 if self.tip == f.PARENT else 420)
        return super()._call(method, args)

    def offer(self):
        return int(self.service.offer(dict(owner=CLIENT, head_hash=self.tip, done=[]))['range'])


class LostPlaces(unittest.TestCase):
    def setUp(self):
        self.enterContext(patch.object(f, 'ANCHOR', f.CHAIN))
        self.path = Path(self.enterContext(tempfile.TemporaryDirectory())) / 'peer.sqlite'
        self.db = self.enterContext(closing(sqlite3.connect(self.path)))
        p = Peer(self.path, f.PARENT, f.ISSUE)
        self.claims = {}
        for n in NUMBERS:
            actor = f.ALICE if n in TARGETS else f.BOB
            piece = f.reservation(n, actor, issued=f.ISSUE - NUMBERS.index(n)*50)
            payload = f.Expiry.payload(SimpleNamespace(g=p), piece)
            self.assertTrue(p.gold_settlement.stage_report(payload)['report_staged'])
            self.claims[n] = f.GoldReport(f.CHAIN, piece.request, n, 0, actor, '44'*32, '55'*32)
        from gold_audit_proof import ReportBatch
        self.batch = ReportBatch(self.claims.values(), owned=True)
        self.assertEqual([self.batch.positions[r.request] for r in self.claims.values()], list(range(6)))
        self.now = f.ISSUE + 3*86400
        self.assertEqual(self.count('compact_gold_report_places'), 0)

    def count(self, table):
        return self.db.execute('SELECT count(*) FROM ' + table).fetchone()[0]

    def expire_without_child(self):
        p = Peer(self.path, f.PARENT, self.now)
        p.service.window()
        self.assertEqual(self.count('expired_self_reports'), 3)
        self.assertEqual(self.count('compact_gold_reports'), 3)
        self.assertEqual(self.count('compact_gold_report_places'), 0)

    def check_recovered(self, q):
        self.assertEqual(q.offer(), 103)
        for n in TARGETS:
            item = self.claims[n]
            place = q.gold_settlement.batches.report_place(item.request, item.owner, 440, item, strict=True)
            pos, path = self.batch.path_for(item.request)
            self.assertEqual(place, dict(block=f.BLOCK, height=22, position=pos, path=path))
        self.assertEqual(q.service.reserve(self.now).range, 103)

    def test_before_retiring_a_complete_legacy_cohort(self):
        q = Peer(self.path, TIP, self.now, self.batch.root)
        self.check_recovered(q)
        self.assertEqual(self.count('expired_self_reports'), 0)

    def test_incomplete_observation_defers_only_this_cohort_for_one_draw(self):
        for endpoint in ('getblockheader', 'getblockhash', 'getblock'):
            for mode in ('local', 'light'):
                with self.subTest(endpoint=endpoint, mode=mode):
                    path = self.path.with_name(endpoint + '-' + mode + '.sqlite')
                    with closing(sqlite3.connect(path)) as copy:
                        self.db.backup(copy)
                    q = Peer(path, TIP, self.now, self.batch.root)
                    read = q._call
                    failures = []

                    def missing(method, args):
                        if method == endpoint and not failures:
                            failures.append(method)
                            raise f.CoreObservationError('Observation not ready')
                        return read(method, args)

                    with patch.object(q, '_call', missing):
                        result = q.service.reserve(self.now).range if mode == 'local' else q.offer()
                    self.assertEqual(failures, [endpoint])
                    self.assertEqual(result, 103)
                    with closing(sqlite3.connect(path)) as db:
                        self.assertEqual(db.execute('SELECT count(*) FROM expired_self_reports').fetchone()[0], 0)
                        self.assertEqual(db.execute('SELECT count(*) FROM compact_gold_report_places').fetchone()[0], 0)
                    q.service.window()
                    with closing(sqlite3.connect(path)) as db:
                        self.assertEqual(db.execute('SELECT count(*) FROM compact_gold_report_places').fetchone()[0], 3)

    def test_archived_observation_gap_cannot_reissue_on_restart(self):
        self.expire_without_child()
        for endpoint, invalid in [('getblockheader', {}), ('getblockhash', 'x'), ('getblock', {})]:
            with self.subTest(endpoint=endpoint):
                q = Peer(self.path, TIP, self.now, self.batch.root)
                read = q._call
                with patch.object(q, '_call', lambda m, a: invalid if m == endpoint else read(m, a)):
                    self.assertEqual(q.offer(), 103)
                self.assertEqual(self.count('compact_gold_report_places'), 0)
        self.check_recovered(q)

    def test_incomplete_coinbase_never_caches_an_absent_root(self):
        self.expire_without_child()
        for invalid in ([], [{}], [{'scriptPubKey': {}}], [{'scriptPubKey': {'hex': 'xx'}}]):
            with self.subTest(vout=invalid):
                q = Peer(self.path, TIP, self.now, self.batch.root)
                read = q._call
                with patch.object(q, '_call', lambda m, a: {'tx': [{'vout': invalid}]} if m == 'getblock' else read(m, a)):
                    self.assertEqual(q.offer(), 103)
                self.assertEqual(self.count('compact_gold_report_places'), 0)
                self.assertEqual(q.gold_settlement.batches.block_report_root(f.BLOCK), self.batch.root)
        self.check_recovered(q)

    def test_restart_after_expiry_restores_paths_and_no_lease(self):
        self.expire_without_child()
        q = Peer(self.path, TIP, self.now, self.batch.root)
        self.check_recovered(q)
        self.assertEqual(self.count('compact_gold_reports'), 3)
        self.assertEqual(self.count('compact_gold_assignments'), 3)
        self.assertEqual(self.db.execute('SELECT included_in FROM expired_self_reports').fetchall(), [(TIP,)]*3)
        other = Peer(self.path, f.FORK, self.now, self.batch.root)
        self.assertEqual(other.offer(), 26)
        self.assertEqual(self.db.execute('SELECT included_in FROM expired_self_reports').fetchall(), [(None,)]*3)

    def test_missing_member_or_wrong_root_never_guesses_a_subset(self):
        self.expire_without_child()
        q = Peer(self.path, TIP, self.now, 'ff'*32)
        self.assertEqual(q.offer(), 26)
        with self.db:
            self.db.execute('DELETE FROM compact_gold_reports WHERE request_id=?', (self.claims[50].request,))
        q = Peer(self.path, TIP, self.now, self.batch.root)
        self.assertEqual(q.offer(), 26)
        self.assertEqual(self.count('compact_gold_report_places'), 0)

    def test_candidate_on_the_losing_branch_cannot_mask_the_winning_root(self):
        from gold_audit_proof import ReportBatch
        member = self.claims[26]
        stale = ReportBatch([member], owned=True)
        position, path = stale.path_for(member.request)
        with self.db:
            self.db.execute('INSERT INTO compact_gold_report_places VALUES (?,?,?,?,?,?,?)',
                            (f.CHAIN, f.PARENT, stale.root, member.request, member.owner, position, json.dumps(path)))
        q = Peer(self.path, TIP, self.now, self.batch.root)
        self.assertEqual(q.offer(), 103)
        self.assertEqual(self.count('expired_self_reports'), 0)
        self.assertEqual(self.count('compact_gold_report_places'), 4)

    def test_only_requested_positions_and_one_shared_parent_rebuilt(self):
        self.expire_without_child()
        q = Peer(self.path, TIP, self.now, self.batch.root)
        q.window = [26, 91, 103]  # 71 now absent from the open plan.
        original = q.gold_settlement.batches.report_batch
        with patch.object(q.gold_settlement.batches, 'report_batch', wraps=original) as build:
            self.assertEqual(q.offer(), 103)
            self.assertEqual(q.offer(), 103)
            self.assertEqual(build.call_count, 1)
        self.assertEqual(self.count('compact_gold_report_places'), 2)
        q = Peer(self.path, TIP, self.now, self.batch.root)
        self.assertEqual(q.offer(), 103)
        self.assertEqual(self.count('compact_gold_report_places'), 3)

    def test_moving_head_cannot_install_recovered_positions(self):
        self.expire_without_child()
        q = Peer(self.path, TIP, self.now, self.batch.root)
        read = q._call
        def move(method, args):
            if method == 'getblock':
                with closing(sqlite3.connect(self.path, timeout=0)) as db:
                    db.execute('BEGIN EXCLUSIVE')
                    db.rollback()
                q.tip = f.FORK
            return read(method, args)
        q._call = move
        with self.assertRaises(f.HeadChanged):
            q.offer()
        self.assertEqual(self.count('compact_gold_report_places'), 0)

    def test_owner_can_open_before_any_new_draw_without_writing_a_place(self):
        from test_opening_place import Fixture, BEACON
        from relay_open_audits import report_wire
        from open_gold_audits import place_from_wire

        self.expire_without_child()
        node = Fixture(self.path)
        self.addCleanup(node.service.stop)
        node.chain = {21: f.PARENT, 22: f.BLOCK, 23: BEACON, 440: TIP}
        node.headers = {block: dict(hash=block, height=h, confirmations=441-h) for h, block in node.chain.items()}
        node.roots = {f.BLOCK: self.batch.root}
        node.light_door = f.LightDoor(clock=lambda: self.now)
        owner = self.claims[26].owner
        retained = [replace(self.claims[n], assigned_ticket='01') for n in TARGETS]

        def ask(reports):
            return node.service.miner_work(owner, [report_wire(r) for r in reports])['open']

        wrong = replace(retained[0], count_root='22'*32)
        self.assertEqual(ask([wrong]), [])
        self.assertEqual(self.count('compact_gold_report_places'), 0)
        work = ask(retained)
        self.assertEqual(len(work), 3)
        for item, report in zip(work, retained):
            pos, path = self.batch.path_for(report.request)
            self.assertEqual(item['request'], report.request)
            self.assertEqual(place_from_wire(item['place']), (f.BLOCK, pos, tuple(path)))
        self.assertEqual(self.count('compact_gold_report_places'), 0)
        self.assertEqual(self.db.execute('SELECT included_in FROM expired_self_reports').fetchall(), [(None,)]*3)
        node.chain[22] = f.FORK
        node.roots[f.FORK] = 'aa'*32
        self.assertEqual(ask(retained), [])

    def test_extra_same_parent_candidate_does_not_authorize_a_subset(self):
        self.expire_without_child()
        p = Peer(self.path, f.PARENT, self.now)
        piece = f.reservation(99, f.BOB, issued=self.now)
        p.gold_settlement.stage_report(f.Expiry.payload(SimpleNamespace(g=p), piece))
        q = Peer(self.path, TIP, self.now, self.batch.root)
        self.assertEqual(q.offer(), 26)
        self.assertEqual(self.count('compact_gold_report_places'), 0)


if __name__ == '__main__':
    unittest.main()
