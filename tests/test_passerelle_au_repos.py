"""ALEX, 24 Dec 2026: a node that does not mine used 0.78 core for good. Three quarters of it was one question, asked
each second: which finished reports still wait for their block. Its answer walked every report past its hour the node
ever kept (3,734 of them, 1.1 to 1.6 s of processor). The same reports must be found, in the same order, at the same
second, at a cost that does not follow the history; and the threads that read the node's database every second or two
keep their connections, without ever reading an old state.
"""
from contextlib import closing
import json
from pathlib import Path
import random
import sqlite3
import sys
import tempfile
import threading
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

SOURCE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SOURCE / p) for p in ("src/engine/gold", "src/engine/runtime_host", "src/protocol", "tests")]

import autonomous_rounds
from autonomous_rounds import AutonomousRounds
from compact_gold_batches import CompactGoldBatches
import self_reservations
import test_depots_vivants
import test_prior_audits_shown as shown

GENESIS = test_depots_vivants.GENESIS


def staged_before(self):
    """AutonomousRounds._staged as Beta 146 had it: the answers every other way of asking must give."""
    store = getattr(getattr(self.service.gateway, "gold_settlement", None), "database", None)
    now = int(time.time())
    with closing(sqlite3.connect(str(store), timeout=2)) as db:
        (rows,), = db.execute("""SELECT json_group_array(json_array(request_id,report_id,hex(script)))
                                 FROM (SELECT * FROM compact_gold_deposits WHERE genesis=? AND deadline>?
                                       UNION ALL SELECT * FROM compact_gold_deposits WHERE genesis=?
                                       AND request_id IN (SELECT value FROM json_each(?)) AND deadline<=?)
                                 WHERE typeof(script)='blob'""",
                              (self.service.genesis, now, self.service.genesis,
                               json.dumps(list(self.audited_reports() or ())), now))
    return [(request, report, bytes.fromhex(script)) for request, report, script in json.loads(rows)]


def steps(work):
    """How many times SQLite ran a hundred instructions during work(): a cost that no other program disturbs."""
    count, connect = [0], sqlite3.connect

    def tick():
        count[0] += 1

    def counted(*a, **k):
        db = connect(*a, **k)
        db.set_progress_handler(tick, 100)
        return db
    with patch.object(sqlite3, "connect", counted):
        work()
    return count[0]


class Store(test_depots_vivants.LiveDeposits):
    """Its store: 1,000 reports, 990 of them past their hour, on the tables of a real node."""

    def rounds(self, audited=()):
        service = SimpleNamespace(genesis=GENESIS, gateway=SimpleNamespace(
            gold_settlement=SimpleNamespace(database=self.path)))
        return SimpleNamespace(service=service, audited_reports=lambda: audited)

    def add(self, rows):
        with closing(sqlite3.connect(self.path)) as db, db:
            db.executemany("INSERT INTO compact_gold_deposits VALUES (?,?,?,?,?,?)", rows)

    @staticmethod
    def quick(connect):
        """The disk is not what is judged here."""
        def opened(*a, **k):
            db = connect(*a, **k)
            db.execute("PRAGMA synchronous=OFF")
            return db
        return opened

    test_the_live_deposits_are_found_without_reading_the_past = None

    def test_the_same_reports_in_the_same_order(self):
        rng, now = random.Random(148), int(time.time())
        self.enterContext(patch.object(sqlite3, "connect", self.quick(sqlite3.connect)))
        self.add([(GENESIS, f"{i % 400:064x}", f"r{i}", "p", now + rng.choice([-7200, -1, 0, 0, 30, 30, 5000]),
                   rng.choice([b"a" * 40, b"b" * 9000, "not a blob"])) for i in range(1200)])
        self.add([("cd" * 32, f"{i:064x}", "r", "p", now + 60, b"elsewhere") for i in range(20)])
        known = [f"{i:064x}" for i in range(1010)]
        for turn in range(25):
            asked = frozenset(rng.sample(known, rng.choice([0, 0, 1, 7, 60])))
            with patch.object(time, "time", lambda at=now + rng.choice([-9000, -1, 0, 1, 31, 3599, 3600, 9000]): at):
                rounds = self.rounds(asked if turn % 9 else None)
                self.assertEqual(AutonomousRounds._staged(rounds), staged_before(rounds))

    def test_the_cost_does_not_follow_the_history(self):
        rounds = self.rounds(frozenset(f"{i:064x}" for i in (1, 2, 3)))
        small = steps(lambda: AutonomousRounds._staged(rounds))
        now = int(time.time())
        self.add([(GENESIS, f"{i:064x}", "r", "p", now - 3600, b"s" * 3700) for i in range(1000, 5000)])
        self.assertEqual(len(AutonomousRounds._staged(rounds)), 13)
        self.assertLessEqual(steps(lambda: AutonomousRounds._staged(rounds)), small + 2)
        self.assertGreater(steps(lambda: staged_before(rounds)), 5 * small + 50, "the reports past their hour were walked")

    def test_the_recent_placed_batches_are_found_by_their_height(self):
        batches = CompactGoldBatches(SimpleNamespace(genesis=GENESIS), self.path)
        with closing(sqlite3.connect(self.path)) as db, db:
            db.executemany("INSERT INTO compact_gold_placed_batches VALUES (?,?,?,?)",
                           [(GENESIS, f"{i:064x}", i, b"p" * 4000) for i in range(900)])
        self.assertEqual([row for row, _ in batches.placement_page(894, 897, 4, False)], [898, 899, 900, 895])
        few = steps(lambda: batches.placement_page(894, 0, 16, False))
        self.assertLess(few, 40, "900 batches kept, 6 read")

    # ------------------------------------------------------------------ connections kept by the periodic threads
    def test_a_kept_connection_reads_what_was_just_written(self):
        for journal in ("DELETE", "WAL"):
            with closing(sqlite3.connect(self.path)) as db:
                db.execute(f"PRAGMA journal_mode={journal}").fetchone()
            opened, connect, now = [], sqlite3.connect, int(time.time())
            rounds = self.rounds(frozenset())

            def counted(*a, **k):
                opened.append(a)
                return connect(*a, **k)
            with self_reservations.kept_reads(), patch.object(sqlite3, "connect", counted):
                before = len(AutonomousRounds._staged(rounds))
                for i in range(20):
                    with closing(connect(self.path, timeout=0)) as db, db:  # a writer never waits for this reader
                        db.execute("INSERT INTO compact_gold_deposits VALUES (?,?,?,?,?,?)",
                                   (GENESIS, f"{9000 + i:064x}", journal, "p", now + 900, b"new"))
                    self.assertEqual(len(AutonomousRounds._staged(rounds)), before + i + 1, "seen at the next turn")
                self.assertEqual(len(opened), 1, "one connection for the life of the thread")
            AutonomousRounds._staged(rounds)
            self.assertIsNone(getattr(self_reservations._KEPT, "open", None), "nothing stays open after the thread")

    def test_a_cursor_left_half_read_holds_nothing(self):
        """Taken out of its reading it fails aloud, and the next turn still sees what was written meanwhile."""
        with closing(sqlite3.connect(self.path)) as db:
            db.execute("PRAGMA journal_mode=WAL").fetchone()
        count = "SELECT count(*) FROM compact_gold_deposits"
        with self_reservations.kept_reads():
            with self_reservations.reading(self.path) as first:
                (before,), = first.execute(count)
                left = first.execute("SELECT request_id FROM compact_gold_deposits")
                left.fetchone()
            with self.assertRaises(sqlite3.ProgrammingError):
                left.fetchone()
            self.add([(GENESIS, "ab" * 32, "late", "p", 1, b"new")])
            with self_reservations.reading(self.path) as db:
                self.assertIs(db, first)
                self.assertEqual(db.execute(count).fetchall(), [(before + 1,)])

    def test_two_placed_batches_of_one_height_leave_in_a_fixed_order(self):
        batches = CompactGoldBatches(SimpleNamespace(genesis=GENESIS), self.path)
        batches.MAX_PLACED_BATCHES = 2
        with closing(sqlite3.connect(self.path)) as db, db:
            db.executemany("INSERT INTO compact_gold_placed_batches VALUES (?,?,?,?)",
                           [(GENESIS, block * 32, 7, b"p") for block in ("cc", "aa", "bb")])
        with patch.object(batches, "_keep_places"), patch.object(batches, "_index_piece"), \
                patch("compact_gold_batches.rules_for", return_value=SimpleNamespace(report_audits_from=0)):
            batches.keep_placed("dd" * 32, "ee" * 32, 6, None, [], b"p")
        self.assertEqual([row for row, _ in batches.placement_page(0, 0, 9, False)], [2, 3], "the last two received")

    def test_a_failed_connection_is_never_used_again(self):
        with self_reservations.kept_reads():
            with self_reservations.reading(self.path) as first:
                pass
            with self_reservations.reading(self.path) as db:
                self.assertIs(db, first)
                with self_reservations.reading(self.path) as nested:
                    self.assertIsNot(nested, first)
            with self.assertRaises(sqlite3.Error), self_reservations.reading(self.path) as db:
                db.execute("SELECT * FROM nothing_here")
            with self_reservations.reading(self.path) as db:
                self.assertIsNot(db, first)
                self.assertEqual(db.execute("SELECT 1").fetchall(), [(1,)])
                other = []
                thread = threading.Thread(target=lambda: other.append(getattr(self_reservations._KEPT, "open", None)))
                thread.start(), thread.join()
                self.assertEqual(other, [None], "each thread has its own, and only one that asked for it")


class SameDecisions(shown.Bench):
    """The whole life of three tickets on two nodes: finished, audited, placed in a block, settled. Same pages, same
    offers, same receipts and the same questions to Core, turn by turn, as with the reading of Beta 146."""

    def life(self):
        self.folder = self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))
        self.calls, self.events, self.refused = [], [], set()
        self.blocks = {shown.FIRST - 1: shown.OLDER, shown.FIRST: shown.m.PARENT}
        self.clock = shown.Clock()
        self.net = shown.Net(self.clock)
        self.net.link(1, 2)
        asked, seen, answer = [], [], shown.Node.rpc

        def rpc(node, method, args):
            asked.append((node.name, method, json.dumps(args, default=str)[:300]))
            return answer(node, method, args)

        def note(*nodes):
            for node in nodes:
                rounds = node.service.autonomous
                seen.append((node.name, node.page(), rounds.offers(shown.m.OWNER, node.head()["head_hash"]),
                             sorted(rounds.audited_reports()), sorted(node.service.receipt_pieces.items())))
        with patch.object(shown.Node, "rpc", rpc):
            wizz, alex = self.node(1, finished=False), self.node(2, finished=False)
            for node in (wizz, alex):  # the table of a real node: its rows come in the order of its keys
                with closing(sqlite3.connect(node.database)) as db, db:
                    db.execute("DROP TABLE compact_gold_deposits")
                    db.execute("""CREATE TABLE compact_gold_deposits (genesis TEXT NOT NULL, request_id TEXT NOT NULL,
                        report_id TEXT NOT NULL, proof TEXT NOT NULL, deadline INTEGER NOT NULL, script BLOB NOT NULL,
                        PRIMARY KEY(genesis,request_id,report_id)) WITHOUT ROWID""")
                    db.execute("CREATE INDEX compact_gold_deposit_deadline ON compact_gold_deposits(genesis,deadline)")
            wizz.finish(*self.placed)
            note(wizz, alex)
            for node in (wizz, alex):  # at rest: nothing moves
                for _ in range(5):
                    node.service.step()
            rest = len(asked)
            for _ in range(5):
                wizz.service.step(), alex.service.step()
            rest = len(asked) - rest
            alex.finish(*self.placed)  # reports that arrive are offered at the next turn, not at the next block
            note(wizz, alex)
            self.work(wizz)
            note(wizz, alex)
            with closing(sqlite3.connect(wizz.database)) as db, db:
                db.execute("UPDATE compact_gold_deposits SET deadline=?", (int(time.time()) - 5,))  # their hour is over
            note(wizz, alex)
            self.blocks[shown.m.HEIGHT] = shown.m.vectors.beacon(69)  # a rival block, then the one that holds them
            wizz.height = alex.height = shown.m.HEIGHT
            note(wizz, alex)
            self.blocks[shown.m.HEIGHT] = shown.m.BLOCK
            note(wizz, alex)
            note(wizz, alex)
        return seen, asked, rest

    def test_the_same_life_with_both_readings(self):
        now = self.life()
        with self_reservations.kept_reads():
            kept = self.life()
        with patch.object(AutonomousRounds, "_staged", staged_before):
            before = self.life()

        def bare(run):
            return json.loads(json.dumps(run, default=str))
        self.assertEqual(bare(now), bare(before))
        self.assertEqual(bare(kept), bare(before))
        self.assertLessEqual(before[2], 30, "Core is asked little while nothing moves")


if __name__ == "__main__":
    unittest.main()
