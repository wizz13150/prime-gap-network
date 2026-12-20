"""The reports a node still has to see audited, read from its own validated blocks.

A node keeps its place: it reads each block once, across restarts. The newest blocks are read first,
then the older ones in the background, so that a node joining an old chain works at once and still
finds every report that waits. The file is a cache of the chain: losing it only costs a new reading.

The local Core has already checked every signature and every point of these deposits when it accepted
the block (VerifyAutonomousDeposits). They are read here without doing that work again.
"""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
from types import SimpleNamespace

from autonomous_audits import Placed
from autonomous_deposit import Deposit

VALIDATED = SimpleNamespace(secp256k1=SimpleNamespace(GE=SimpleNamespace(from_bytes_xonly=lambda data: data)))
DEPTH = 288  # two days of blocks stay, settled or not, to follow a reorganisation without a new reading
CHUNK = 64  # blocks read in one turn of the service


def validated(*_):
    return True


class ReportIndex:
    def __init__(self, chain, path=None):
        self.chain, self.path = chain, None if path is None else Path(path)
        self._reset()
        self._load()

    def _reset(self):
        self.blocks = {}  # height -> (hash, reports), settled blocks older than DEPTH left out
        self.settled = {}  # subject -> tip where it was seen settled
        self.dropped = {}  # height of a block left out -> (its hash, that same tip), while a reorganisation can undo it
        self.again = {}  # height -> hash of the blocks to read again: what settled their reports may have left
        self.low = self.high = None  # every block of [low, high] was read, each one the parent of the next
        self.below = None  # hash of the parent of the lowest one
        self.floor = 0  # what happened up to this height is final here: a branch that left below it is read anew
        self._whole, self._changed = True, set()

    def pending(self):
        return {p.subject: p for h in sorted(self.blocks) for p in self.blocks[h][1] if p.subject not in self.settled}

    def stands_on(self, tip):
        """What the chain says at this tip can be kept only once the block of this tip was read."""
        return self.high in self.blocks and self.blocks[self.high][0] == tip

    def requests(self):
        """The requests of the reports held by the blocks read, audited or not."""
        return {p.deposit.report.request for _, reports in self.blocks.values() for p in reports}

    def settle(self, subject):
        self.settled.setdefault(subject, self.high)

    def advance(self, first, height, block_hash, read):
        """Read at most CHUNK blocks of [first, height]. True once all of them were read. The branch can change
        during the reading: it stops at a block that does not follow its neighbour, and the next call goes on."""
        self._follow(height, block_hash)
        if self.high is None:
            self.low, self.high = height + 1, height
        turns = CHUNK
        while turns and self.high < height:
            if not self._read(self.high + 1, read):
                return False
            self.high += 1
            turns -= 1
        while turns and self.again:
            h = max(self.again)
            at, _, reports = read(h)
            if at != self.again[h]:  # another branch, for a moment: this block is below the floor, it stays the one
                return False
            self.blocks[h] = at, reports
            self._changed.add(h)
            del self.again[h]
            turns -= 1
        while turns and self.low > first:
            if not self._read(self.low - 1, read):
                return False
            self.low -= 1
            turns -= 1
        return self.high == height and self.low <= first and not self.again

    def _read(self, height, read):
        at, parent, reports = read(height)
        if height > self.high >= self.low and parent != self.blocks[self.high][0]:
            return False
        if height < self.low:
            if self.below not in (None, at):
                return False
            self.below = parent
        self.blocks[height] = at, reports
        self._changed.add(height)
        return True

    def _follow(self, height, block_hash):
        """Forget the blocks that left the branch. A report seen settled after the last common block is asked
        again, even when its own block is old: the block that settled it may have left too."""
        if self.high is None:
            return
        for h in range(self.high, max(self.low, self.floor, self.high - DEPTH) - 1, -1):
            if h <= height and h in self.blocks and self.blocks[h][0] == block_hash(h):
                break
        else:
            self._reset()
            return
        if h < self.high:
            for gone in [k for k in self.blocks if k > h]:
                del self.blocks[gone]
                self._changed.add(gone)
            self.high = h
            self.settled = {s: tip for s, tip in self.settled.items() if tip <= h}
            self.again |= {k: at for k, (at, tip) in self.dropped.items() if tip > h}
            self.dropped = {k: (at, tip) for k, (at, tip) in self.dropped.items() if tip <= h}

    def keep(self):
        """After the reports were asked: drop the old settled blocks, then save what changed."""
        self.floor = max(self.floor, self.high - DEPTH)  # a reorganisation lowers high, never this floor
        for h in [h for h, (_, reports) in self.blocks.items() if h <= self.floor
                  and all(p.subject in self.settled for p in reports)]:
            seen = max((self.settled[p.subject] for p in self.blocks[h][1]), default=0)
            if seen > self.floor:
                self.dropped[h] = self.blocks[h][0], seen
            del self.blocks[h]
            self._changed.add(h)
        self.dropped = {h: (at, tip) for h, (at, tip) in self.dropped.items() if tip > self.floor}
        kept = {p.subject for _, reports in self.blocks.values() for p in reports}
        self.settled = {s: tip for s, tip in self.settled.items() if s in kept}
        if self.path is None:
            return
        try:
            with closing(sqlite3.connect(self.path, timeout=2)) as db, db:
                db.execute("CREATE TABLE IF NOT EXISTS place (chain TEXT, low INTEGER, high INTEGER, settled TEXT)")
                db.execute("CREATE TABLE IF NOT EXISTS blocks (height INTEGER PRIMARY KEY, hash TEXT, reports TEXT)")
                if self._whole:
                    db.execute("DELETE FROM blocks")
                for h in (self.blocks if self._whole else self._changed):
                    if h in self.blocks:
                        block, reports = self.blocks[h]
                        db.execute("INSERT OR REPLACE INTO blocks VALUES (?,?,?)", (h, block, json.dumps(
                            [[p.deposit.script().hex(), p.position, p.path] for p in reports])))
                    else:
                        db.execute("DELETE FROM blocks WHERE height=?", (h,))
                db.execute("DELETE FROM place")
                db.execute("INSERT INTO place VALUES (?,?,?,?)",
                           (self.chain, self.low, self.high, json.dumps(
                               [self.settled, sorted(self.dropped.items()), sorted(self.again.items()), self.below, self.floor])))
            self._whole, self._changed = False, set()
        except (OSError, sqlite3.Error):
            self._whole = True  # the blocks remain the only truth: write everything next time

    def _load(self):
        if self.path is None or not self.path.is_file():
            return
        try:
            with closing(sqlite3.connect(self.path, timeout=2)) as db:
                chain, low, high, settled = db.execute("SELECT chain,low,high,settled FROM place").fetchone()
                rows = db.execute("SELECT height,hash,reports FROM blocks").fetchall()
            if chain != self.chain:
                return
            blocks = {h: (block, tuple(Placed(Deposit.read(chain, bytes.fromhex(script), VALIDATED, validated),
                                              h, block, position, tuple(path))
                                       for script, position, path in json.loads(reports)))
                      for h, block, reports in rows}
            settled, dropped, again, below, floor = json.loads(settled)
            if not low <= high or any(h not in blocks for h in range(max(low, floor + 1), high + 1)):
                return
            self.blocks, self.low, self.high = blocks, low, high
            self.settled, self.dropped, self.again = dict(settled), {h: tuple(v) for h, v in dropped}, dict(again)
            self.below, self.floor = below, floor
            self._whole = False
        except (OSError, sqlite3.Error, TypeError, ValueError, KeyError):
            self._reset()
