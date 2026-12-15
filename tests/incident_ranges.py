"""Physical ticket incidents. Shared fixtures, no live RPC or persistent database."""
from hashlib import sha256
import json
from pathlib import Path
import sqlite3
import unittest
from unittest.mock import patch
import test_expired_self_reports as exp
import test_settled_draw as draw

# Original M12 sample. Keep its synthetic cases alongside the full H487 sample.
KNOWN = (9, 50, 868, 964, 1002, 1087)
SYNTHETIC = tuple(range(869, 887)) + tuple(range(1003, 1008))
TICKETS = tuple(sorted(KNOWN + SYNTHETIC))
MODES = (None, 'frontier', 'lowest_unsearched')


def observed_pairs():
    """Ticket number, sorted settlement heights and an unordered pair of opaque owners.

    The H487 snapshots do not identify which owner settled first. The replay
    exercises both orders. These labels identify owners, never the audit payees.
    """
    rows = json.loads(Path(__file__).with_name('paires_h487.json').read_text(encoding='utf-8'))
    # Pin all 58 heights and the four owners' incidence across the 29 tickets.
    digest = sha256(json.dumps(rows, separators=(',', ':')).encode('ascii')).hexdigest()
    if digest != 'b1b7202e0077c0416914cf5d059eab30e5dabe23374efbf7d46bdde29ec231c3':
        raise ValueError('H487 ticket, height or owner relation changed')
    scripts = {key: '0014' + f'{ord(key):02x}' * 20 for key in 'ABCD'}
    return tuple((n, a, b, scripts[left], scripts[right]) for n, (a, b), (left, right) in rows)


class Memory(unittest.TestCase):
    setUp = exp.Expiry.setUp
    restart = exp.Expiry.restart
    stage = exp.Expiry.stage
    payload = exp.Expiry.payload
    batch = exp.Expiry.batch
    archive = exp.Expiry.archive
    candidates = exp.Expiry.candidates
    core = draw.SettledRanges.core

    def new(self, mode, start=0, settled=()):
        self.restart()
        self.core(mode)
        self.g.window = list(range(start, start+400))
        self.settled = [n-1 for n in settled]

    def empty_node(self, key):
        self.path = 'file:inc-' + key + '?mode=memory&cache=shared'
        self.db = sqlite3.connect(self.path)
        self.addCleanup(self.db.close)
        self.assertEqual(self.db.execute("PRAGMA database_list").fetchone()[2], '')
        self.restart()

    def hints(self, indices):
        with self.db:
            self.db.executemany("INSERT OR IGNORE INTO searched_hints VALUES (?,?)",
                                [(exp.CHAIN, str(i)) for i in indices])
