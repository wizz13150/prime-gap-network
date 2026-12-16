"""F20. Each test has its own disposable SQLite file."""
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

from light_gateway import BlockUnknown, CoreObservationError, HeadChanged
from incident_placed9 import BLOCK, FORK, PARENT, BOB, NUMBER, REQUEST, ISSUE_A, ISSUE_B, INCLUSION, SETTLE, Peer


class Selection9(unittest.TestCase):
    def peer(self, *, canonical=False, chunks=False):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        p = Peer(root / "peer.sqlite")
        p.window = [NUMBER, NUMBER + 1]
        if canonical:
            p.deliver(chunks)
            self.assertEqual(p.batches.report_place(REQUEST, BOB, 9, strict=True)["block"], BLOCK)
            self.assertFalse(p.batches.has_canonical(REQUEST, p._head()))
            self.assertFalse(p.service.store.spent(None))
        return p

    def both(self, p, expected):
        self.assertIn(NUMBER, p.service.window()[2])
        self.assertIn(NUMBER, p.service.open_ranges(p.service.window(), NUMBER))
        result = int(p.offer()["range"]), p.local()
        self.assertEqual(result, (expected, expected))

    def test_whole_batch_light_and_local_before_expiry(self):
        self.assertEqual((ISSUE_B - INCLUSION, ISSUE_B - ISSUE_A - 3600, ISSUE_B - SETTLE),
                         (1607, -639, -14519))
        self.both(self.peer(canonical=True), NUMBER + 1)

    def test_chunk_light_and_local(self):
        self.both(self.peer(canonical=True, chunks=True), NUMBER + 1)

    def test_expiry_does_not_invalidate_the_committed_root(self):
        p = self.peer(canonical=True)
        p.now = ISSUE_A + 3601
        self.both(p, NUMBER + 1)

    def test_candidate_with_different_child_root_is_not_committed(self):
        p = self.peer()
        p.candidate()
        self.assertIsNone(p.batches.report_place(REQUEST, BOB, 9, strict=True))
        self.both(p, NUMBER)

    def test_candidate_on_the_tip_has_no_child(self):
        p = self.peer()
        p.tip = PARENT
        p.candidate()
        self.both(p, NUMBER)

    def test_reorg_at_equal_height_changes_both_draws(self):
        p = self.peer(canonical=True)
        p.tip = FORK
        self.assertIsNone(p.batches.report_place(REQUEST, BOB, 9, strict=True))
        self.both(p, NUMBER)

    def test_restart_reorg_and_return_to_original_block(self):
        p = self.peer(canonical=True)
        other = Peer(p.path, tip=FORK, roots=p.roots)
        other.window = p.window
        self.assertEqual(int(other.offer()["range"]), NUMBER)
        other.tip = BLOCK
        self.both(other, NUMBER + 1)

    def test_relay_after_first_draw_at_same_tip(self):
        p = self.peer()
        self.assertEqual(int(p.offer()["range"]), NUMBER)
        p.deliver()
        self.both(p, NUMBER + 1)

    def test_without_an_alternative_defer_both_draws(self):
        p = self.peer(canonical=True)
        p.window = [NUMBER]
        for draw in (p.offer, p.local):
            with self.subTest(path=draw.__name__):
                with self.assertRaisesRegex(CoreObservationError, "issuer_work_window_unavailable"):
                    draw()

    def test_unknown_parent_after_rebuild_does_not_spend_a_lane(self):
        p = self.peer(canonical=True)
        original = p._call
        def read(method, args):
            if method == "getblockheader":
                raise BlockUnknown("parent removed")
            return original(method, args)
        p._call = read
        self.both(p, NUMBER)

    def test_missing_block_body_does_not_clear_a_known_active_parent(self):
        p = self.peer(canonical=True)
        p.batches._block_roots = {}
        original = p._call
        def read(method, args):
            if method == "getblock":
                raise BlockUnknown("missing block data")
            return original(method, args)
        p._call = read
        self.both(p, NUMBER + 1)

    def test_one_unavailable_parent_does_not_block_an_alternative(self):
        p = self.peer(canonical=True)
        original = p._call
        def read(method, args):
            if method == "getblockheader":
                raise CoreObservationError("temporary")
            return original(method, args)
        p._call = read
        self.both(p, NUMBER + 1)

    def test_move_during_check_cannot_issue_old_light_offer(self):
        p = self.peer(canonical=True)
        original = p._call
        def read(method, args):
            if method == "getblockhash":
                p.tip = FORK
            return original(method, args)
        p._call = read
        with self.assertRaises(HeadChanged):
            p.offer()

    def test_identical_parent_members_cost_one_lookup_no_sqlite_lock_across_it(self):
        p = self.peer(canonical=True)
        p.window = [NUMBER, 70, 99]
        original = p._call
        count = []
        def read(method, args):
            if method == "getblockheader":
                count.append(1)
                with closing(sqlite3.connect(p.path, timeout=0)) as db:
                    db.execute("BEGIN EXCLUSIVE")
                    db.rollback()
            return original(method, args)
        p._call = read
        self.assertEqual(int(p.offer()["range"]), 99)
        self.assertEqual(len(count), 1)

    def test_does_not_cancel_a_live_local_ticket(self):
        p = self.peer()
        old = p.service.reserve(p.now)
        p.deliver(fresh=False)
        self.assertEqual(p.service.reserve(p.now), old)
        self.assertEqual(old.deadline, ISSUE_B + 3600)
