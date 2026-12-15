"""Physical ticket incidents. Shared fixtures, no live RPC or persistent database."""
import sqlite3
import unittest
from unittest.mock import patch
import test_expired_self_reports as exp
import test_settled_draw as draw

# Documented ticket numbers and bounds, supplemented by labelled synthetic
# members. The register gives 29 pairs, not all the individual identifiers.
KNOWN = (9, 50, 868, 964, 1002, 1087)
SYNTHETIC = tuple(range(869, 887)) + tuple(range(1003, 1008))
TICKETS = tuple(sorted(KNOWN + SYNTHETIC))
MODES = (None, 'frontier', 'lowest_unsearched')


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
