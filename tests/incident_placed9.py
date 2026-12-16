"""F20. A fresh peer accepts an owned batch through the real relay and uses a disk SQLite database."""
from contextlib import closing
from pathlib import Path
import sqlite3

from test_expired_self_reports import Gateway, CHAIN, BLOCK, PARENT, FORK, ALICE, BOB, LightDoor
from relay_gold import PlacedBatchKind, PlacedChunkKind
from self_reservations import lane_request
from light_gateway import CoreObservationError, HeadChanged

CAROL = "0014" + "56" * 20
NUMBER = 8
ISSUE_A = 1797022905
ISSUE_B = 1797025866
INCLUSION = ISSUE_B - 1607
SETTLE = ISSUE_B + 14519
REQUEST = lane_request(CHAIN, CHAIN, NUMBER)


class Peer(Gateway):
    def __init__(self, path, *, tip=BLOCK, roots=None, now=ISSUE_B):
        self.now, self.path = now, str(path)
        super().__init__(self.path, lambda: self.now)
        self.tip = tip
        self.window = [NUMBER]
        self.roots = {} if roots is None else dict(roots)
        self.light_door = LightDoor(clock=lambda: self.now)
        self.service.store.rng = type("First", (), {"choice": staticmethod(min)})()
        self.headers = 0

    def _head(self):
        return dict(ready=True, genesis=CHAIN, head_hash=self.tip, head_height=8 if self.tip == PARENT else 9)

    def _call(self, method, args):
        if method == "getpgngoldticketplan":
            plan = super()._call(method, args)
            return dict(plan, anchor=CHAIN)
        if method == "getblockheader":
            self.headers += 1
            block, = args
            if block == PARENT:
                return dict(hash=block, height=8, confirmations=1 if self.tip == PARENT else 2)
            assert block in (BLOCK, FORK)
            return dict(hash=block, previousblockhash=PARENT, height=9, confirmations=1 if block == self.tip else -1)
        if method == "getblockhash":
            assert args == [9]
            return self.tip
        return super()._call(method, args)

    def offer(self):
        return self.service.offer(dict(owner=CAROL, head_hash=self.tip, done=[]))

    def local(self):
        return self.service.reserve(self.now).range

    @property
    def batches(self):
        return self.gold_settlement.batches

    def prepare(self, chunks=False):
        # The relay does not transport range numbers. A second member keeps this a real nontrivial branch.
        reports = [[REQUEST, BOB, "44" * 32, "55" * 32],
                   [lane_request(CHAIN, CHAIN, 70), BOB, "66" * 32, "77" * 32]]
        rows = [(req, "0", 0, owner, count, science, None) for req, owner, count, science in reports]
        batch = self.batches.report_batch(CHAIN, rows, owned=True)
        if chunks:
            kind = PlacedChunkKind(self)
            piece, = kind.encode_chunks(BLOCK, PARENT, batch.root, reports)
        else:
            kind = PlacedBatchKind(self)
            piece = kind.encode(BLOCK, PARENT, batch.root, reports)
        return kind, piece, rows, batch

    def deliver(self, chunks=False, *, fresh=True):
        kind, piece, rows, batch = self.prepare(chunks)
        self.roots[BLOCK] = batch.root
        assert kind.verify(piece) is True
        kind.deliver(piece)
        if fresh:
            self.check_saved()
        return batch

    def check_saved(self):
        with closing(sqlite3.connect(self.path)) as db:
            assert Path(db.execute("PRAGMA database_list").fetchone()[2]).samefile(self.path)
            assert db.execute("SELECT COUNT(*) FROM compact_gold_reports").fetchone()[0] == 0
            assert db.execute("SELECT COUNT(*) FROM self_reservations").fetchone()[0] == 0
            assert db.execute("SELECT COUNT(*) FROM compact_gold_report_places WHERE request_id=? AND owner=?",
                              (REQUEST, BOB)).fetchone()[0] == 1

    def candidate(self):
        _, _, rows, batch = self.prepare()
        with closing(sqlite3.connect(self.path)) as db, db:
            self.batches._keep_places(db, CHAIN, PARENT, batch, rows)
        self.check_saved()
        return batch
