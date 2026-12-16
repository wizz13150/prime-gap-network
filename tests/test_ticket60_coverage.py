"""Expired H25 ticket with no local report, after unrelated detailed paths displace it."""
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

import test_expired_self_reports as f
from relay_gold import PlacedBatchKind, PlacedChunkKind, STALE
from light_gateway import CoreObservationError


# Public zero-based ranges from H25. Preserve order and path shape, replace all owner scripts and roots.
MEMBERS = (109, 59, 77, 36, 105, 61, 112, 142, 124)
REQUEST = f.lane_request(f.CHAIN, f.CHAIN, 59)
PARENT, CHILD, HEAD, OTHER, FORK = (n * 32 for n in ('ab', 'bc', 'cd', 'de', 'ef'))
CLIENT = '0014' + '99' * 20


def synthetic():
    return [[f.lane_request(f.CHAIN, f.CHAIN, n), f.ALICE if n == 59 else f.BOB,
             '44' * 32 if n == 59 else f'{n:064x}', '55' * 32 if n == 59 else f'{256+n:064x}']
            for n in MEMBERS]


class Peer(f.Gateway):
    def __init__(self, path, *, tip=HEAD, now=f.ISSUE + 3 * 86400):
        self.now, self.path = now, str(path)
        super().__init__(self.path, lambda: self.now)
        self.tip = tip
        self.window = [59, 60]
        self.light_door = f.LightDoor(clock=lambda: self.now)
        self.service.store.rng = type('First', (), {'choice': staticmethod(min)})()
        self.rows = synthetic()
        rows = [(req, '0', 0, owner, count, science, None) for req, owner, count, science in self.rows]
        self.batch = self.gold_settlement.batches.report_batch(f.CHAIN, rows, owned=True)
        self.roots[CHILD] = self.batch.root
        self.relay = PlacedBatchKind(self)
        self.packet = self.relay.encode(CHILD, PARENT, self.batch.root, self.rows)

    def _head(self):
        height = {PARENT: 24, CHILD: 25, HEAD: 506, FORK: 506}[self.tip]
        return dict(ready=True, genesis=f.CHAIN, head_hash=self.tip, head_height=height)

    def _call(self, method, args):
        if method == 'getpgngoldticketplan':
            return dict(super()._call(method, args), anchor=f.CHAIN)
        if method == 'getblockheader':
            block, = args
            height = {PARENT: 24, CHILD: 25, OTHER: 25}[block]
            active = block == PARENT or block == self._call('getblockhash', [25])
            return dict(hash=block, height=height, previousblockhash=PARENT if height == 25 else None,
                        confirmations=self._head()['head_height']-height+1 if active else -1)
        if method == 'getblockhash':
            assert args == [25]
            return OTHER if self.tip == FORK else CHILD
        return super()._call(method, args)

    def draws(self):
        light = self.service.offer(dict(owner=CLIENT, head_hash=self.tip, done=[]))
        local = self.service.reserve(self.now)
        return int(light['range']), local.range

    def place(self):
        request, actor, count, science = self.rows[1]
        claim = f.GoldReport(f.CHAIN, request, 59, 0, actor, count, science)
        return self.gold_settlement.batches.report_place(REQUEST, actor, 506, claim, strict=True)


class Cover(unittest.TestCase):
    def setUp(self):
        self.path = Path(self.enterContext(tempfile.TemporaryDirectory())) / 'peer.sqlite'

    def received(self, *, chunk=False, pressure=False):
        p = Peer(self.path, tip=CHILD, now=f.ISSUE)
        kind, data = p.relay, p.packet
        if chunk:
            kind = PlacedChunkKind(p)
            data, = kind.encode_chunks(CHILD, PARENT, p.batch.root, p.rows)
        self.assertIs(kind.verify(data), True)
        kind.deliver(data)
        self.assertEqual(p.place()['height'], 25)
        with closing(sqlite3.connect(self.path)) as db, db:
            if pressure:
                batches = p.gold_settlement.batches
                db.execute("""WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<?)
                    INSERT INTO compact_gold_report_places SELECT ?,?,?, printf('%064x', i),?,0,'[]' FROM n""",
                    (batches.MAX_REPORT_PLACES, f.CHAIN, '70' * 32, '80' * 32, f.BOB))
                batches._trim_places(db, f.CHAIN)
                self.assertEqual(db.execute('SELECT count(*) FROM compact_gold_report_places').fetchone()[0],
                                 batches.MAX_REPORT_PLACES)
            else:
                db.execute('DELETE FROM compact_gold_report_places')
            self.assertEqual(db.execute('SELECT count(*) FROM evicted_self_places').fetchone()[0], 0)
            self.assertEqual(db.execute('SELECT count(*) FROM compact_gold_reports').fetchone()[0], 0)
        self.assertIsNone(p.place())

    def test_real_trim_after_relay_without_local_report(self):
        self.received(pressure=True)
        q = Peer(self.path)
        self.assertIs(q.relay.verify(q.packet), STALE)
        self.assertEqual(q.draws(), (60, 60))
        self.assertIsNone(q.place())

    def test_chunk_and_same_height_reorg(self):
        self.received(chunk=True)
        orphan = Peer(self.path, tip=FORK)
        self.assertEqual(int(orphan.service.offer(dict(owner=CLIENT, head_hash=FORK, done=[]))['range']), 59)
        q = Peer(self.path)
        self.assertEqual(q.draws(), (60, 60))

    def test_wrong_root_or_unreadable_piece_cannot_exclude(self):
        for fault in ('root', 'invalid', 'missing', 'orphan'):
            with self.subTest(fault=fault):
                self.path = self.path.with_name(fault + '.sqlite')
                self.received()
                q = Peer(self.path, tip=FORK) if fault == 'orphan' else Peer(self.path)
                if fault == 'root':
                    q.roots[CHILD] = 'aa' * 32
                with closing(sqlite3.connect(self.path)) as db, db:
                    if fault == 'invalid':
                        db.execute('UPDATE compact_gold_placed_batches SET piece=?', (b'{}',))
                    if fault == 'missing':
                        db.execute('DELETE FROM compact_gold_placed_batches')
                self.assertEqual(q.draws(), (59, 59))

    def test_temporary_core_error_is_not_a_permission_to_redraw(self):
        self.received()
        peer = Peer(self.path)
        call = peer._call
        def partial(method, args):
            if method == 'getblock':
                raise CoreObservationError('body unavailable')
            return call(method, args)
        with patch.object(peer, '_call', partial):
            self.assertEqual(peer.draws(), (60, 60))
        # A reorg invalidates the block. The temporary deferral is not a permanent ban.
        # Preserve the already signed local reservation for the next range.
        self.assertEqual(Peer(self.path, tip=FORK).draws(), (59, 60))
        self.assertEqual(Peer(self.path, tip=FORK, now=peer.now+f.HOUR).draws(), (59, 59))

    def test_rebuild_uses_the_retained_packet_after_upgrade_or_rollback(self):
        for chunk in (False, True):
            with self.subTest(chunk=chunk):
                self.path = self.path.with_name(f'old-{chunk}.sqlite')
                self.received(chunk=chunk)
                with closing(sqlite3.connect(self.path)) as db, db:
                    db.execute('DELETE FROM compact_gold_cover_members')
                    db.execute('DELETE FROM compact_gold_cover')
                self.assertEqual(Peer(self.path).draws(),(60,60))
                with closing(sqlite3.connect(self.path)) as db:
                    self.assertEqual(db.execute('SELECT count(*) FROM compact_gold_cover_members').fetchone()[0],9)

    def test_multiple_candidates_one_decode_and_no_sql_lock_across_core(self):
        self.received()
        q = Peer(self.path)
        q.window = [59, 61, 77, 78]
        original, reads = q._call, []
        def check(method, args):
            if method == 'getblockheader':
                reads.append(args)
                with closing(sqlite3.connect(self.path, timeout=0)) as db:
                    db.execute('BEGIN EXCLUSIVE')
                    db.rollback()
            return original(method, args)
        q._call = check
        result = q.service.offer(dict(owner=CLIENT, head_hash=q.tip, done=[]))
        self.assertEqual(int(result['range']), 78)
        self.assertEqual(len(reads), 1)

    def test_delivery_and_path_eviction_during_signature(self):
        q = Peer(self.path)
        signer = q.ticket_assignments.self_signer(f.CHAIN)
        sign = signer.sign
        def intervening(owner, message):
            self.received()
            return sign(owner, message)
        with patch.object(signer, 'sign', intervening):
            with self.assertRaisesRegex(CoreObservationError, 'issuer_work_window_unavailable'):
                q.service.reserve(q.now)
        self.assertIsNone(q.service.store.held(signer.script, q.now))
        self.assertEqual(q.draws(), (60, 60))

    def test_return_of_placed_branch_during_signature_cannot_leave_a_new_lease(self):
        for stage in ('sign', 'verify', 'light'):
            with self.subTest(stage=stage):
                self.path = self.path.with_name(stage + '.sqlite')
                self.received(chunk=stage == 'verify')
                p = Peer(self.path, tip=FORK)
                signer = p.ticket_assignments.self_signer(f.CHAIN)
                store = p.service.store
                who = CLIENT if stage == 'light' else signer.script
                self.assertIsNone(store.held(who, p.now))
                target, method = (signer, 'sign') if stage == 'sign' else (store, 'verify')
                function = getattr(target, method)
                def switch(*args):
                    result = function(*args)
                    p.tip = HEAD
                    return result

                if stage == 'light':
                    offer = p.service.offer(dict(owner=who, head_hash=FORK, done=[]))
                    self.assertEqual(int(offer['range']), 59)
                    with patch.object(f, 'ANCHOR', f.CHAIN):
                        piece = f.reservation(59, who, p.now)
                with patch.object(target, method, switch), self.assertRaises(f.HeadChanged):
                    if stage == 'light':
                        p.service.deposit(dict(head_hash=FORK, reservation=piece.wire()))
                    else:
                        p.service.reserve(p.now)
                after = Peer(self.path, tip=HEAD, now=p.now + 1)
                self.assertIsNone(after.service.store.held(who, after.now))
                self.assertEqual(after.draws(), (60, 60))

    def test_move_during_check_cannot_change_existing_hour_or_block_other_writers(self):
        self.received()
        p = Peer(self.path, tip=FORK)
        original = p._head
        def observed():
            with closing(sqlite3.connect(self.path, timeout=0)) as db:
                db.execute('BEGIN IMMEDIATE')
                db.rollback()
            return original()
        with patch.object(p, '_head', observed):
            accepted = p.service.reserve(p.now)
            self.assertEqual(accepted.range, 59)
            p.tip = HEAD
            self.assertEqual(p.service.reserve(p.now + 1), accepted)
        after = Peer(self.path, tip=HEAD, now=accepted.deadline)
        self.assertEqual(after.draws(), (60, 60))

    def test_writer_contention_requires_fresh_head_for_local_and_light(self):
        for light in (False, True):
            for move in (False, True):
                with self.subTest(light=light, move=move):
                    self.path = self.path.with_name(f'wait-{light}-{move}.sqlite')
                    self.received(chunk=light)
                    p = Peer(self.path, tip=FORK)
                    store = p.service.store
                    who = CLIENT if light else p.signer.script
                    with patch.object(f, 'ANCHOR', f.CHAIN):
                        piece = f.reservation(59, who, p.now)
                    connect = sqlite3.connect
                    seen = []
                    class Contended(sqlite3.Connection):
                        def execute(db, statement, *params):
                            if statement != 'BEGIN IMMEDIATE' or seen:
                                return super().execute(statement, *params)
                            # A real competing SQLite writer intervenes exactly
                            # after the first head check. No thread timing needed.
                            with closing(connect(self.path)) as writer:
                                writer.execute('BEGIN IMMEDIATE')
                                if move:
                                    p.tip = HEAD
                                waiting = super().execute('PRAGMA busy_timeout').fetchone()[0]
                                seen.append(waiting)
                                self.assertEqual(waiting, 0)
                                return super().execute(statement, *params)
                    def reserve():
                        if light:
                            return p.service.deposit(dict(head_hash=FORK, reservation=piece.wire()))['kept']
                        return p.service.reserve(p.now).range == 59
                    def opening(*args, **kwargs):
                        return connect(*args, **kwargs, factory=Contended)
                    with patch.object(sqlite3, 'connect', opening):
                        if move:
                            with self.assertRaises(f.HeadChanged):
                                reserve()
                        else:
                            self.assertTrue(reserve())
                    self.assertEqual(seen, [0])
                    after = Peer(self.path, tip=p.tip, now=p.now + 1)
                    saved = after.service.store.held(who, after.now)
                    if move:
                        self.assertIsNone(saved)
                        self.assertEqual(after.draws(), (60, 60))
                    else:
                        self.assertEqual((saved.range, saved.deadline), (59, p.now + f.HOUR))

    def test_reference_lifetime_tracks_the_packet_and_not_the_path(self):
        for chunk in (False, True):
            with self.subTest(chunk=chunk):
                self.path = self.path.with_name(f'trim-{chunk}.sqlite')
                self.received(chunk=chunk)
                p = Peer(self.path, tip=CHILD, now=f.ISSUE)
                kind, data = p.relay, p.packet
                if chunk:
                    kind = PlacedChunkKind(p)
                    data, = kind.encode_chunks(CHILD, PARENT, p.batch.root, p.rows)
                self.assertIs(kind.verify(data), True)
                kind.deliver(data)
                with closing(sqlite3.connect(self.path)) as db:
                    self.assertEqual(db.execute('SELECT count(*) FROM compact_gold_cover').fetchone()[0], 1)
                    self.assertEqual(db.execute('SELECT count(*) FROM compact_gold_cover_members').fetchone()[0], 9)
                limit = 'MAX_PLACED_CHUNKS' if chunk else 'MAX_PLACED_BATCHES'
                with patch.object(type(p.gold_settlement.batches), limit, 0):
                    kind.deliver(data)
                with closing(sqlite3.connect(self.path)) as db, db:
                    self.assertEqual(db.execute('SELECT count(*) FROM compact_gold_cover').fetchone()[0], 0)
                    self.assertEqual(db.execute('SELECT count(*) FROM compact_gold_cover_members').fetchone()[0], 0)
                    db.execute('DELETE FROM compact_gold_report_places')
                self.assertEqual(Peer(self.path).draws(), (59, 59))

    def test_a_slot_must_prove_the_requested_member(self):
        self.received()
        with closing(sqlite3.connect(self.path)) as db, db:
            absent = f.lane_request(f.CHAIN, f.CHAIN, 58)
            db.execute('INSERT INTO compact_gold_cover_members SELECT id,? FROM compact_gold_cover', (absent,))
        q = Peer(self.path)
        q.window = [58, 59]
        self.assertEqual(q.draws(), (58, 58))


if __name__ == '__main__':
    unittest.main()
