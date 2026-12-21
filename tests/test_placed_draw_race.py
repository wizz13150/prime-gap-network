"""V2 tests. A signature is still a proposal. Preserve every lease already held."""
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

from incident_placed9 import BLOCK, FORK, PARENT, BOB, NUMBER, REQUEST, ISSUE_B, Peer, CHAIN, CAROL
from light_gateway import CoreObservationError, HeadChanged
import test_expired_self_reports as exp


class Proposal(unittest.TestCase):
    def peer(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        p = Peer(root / "peer.sqlite")
        p.window = [NUMBER, NUMBER + 1]
        return p

    def stale_selection(self, deliver, *, next_number):
        p = self.peer()
        signer = p.ticket_assignments.self_signer(CHAIN)
        original = signer.sign
        seen = []
        def competing(owner, message):
            deliver(p)
            seen.append(True)
            return original(owner, message)
        with patch.object(signer, "sign", competing):
            with self.assertRaisesRegex(CoreObservationError, "issuer_work_window_unavailable"):
                p.service.reserve(p.now)
        self.assertEqual(seen, [True])
        self.assertIsNone(p.service.store.held(signer.script, p.now))
        with closing(sqlite3.connect(p.path)) as db:
            for table in ("self_reservations", "own_reservation_hours", "retired_reservation_hours"):
                self.assertEqual(db.execute("SELECT COUNT(*) FROM " + table).fetchone(), (0,))
        self.assertEqual(int(p.offer()["range"]), next_number)
        self.assertEqual(p.local(), next_number)

    def test_draw_taken_during_signing_reselects_before_reply(self):
        p = self.peer()
        signer = p.ticket_assignments.self_signer(CHAIN)
        original = signer.sign
        calls = []
        with patch.object(exp, "ANCHOR", CHAIN):
            rival = exp.reservation(NUMBER, CAROL, p.now - 1)

        def competing(owner, message):
            calls.append(message)
            if len(calls) == 1:
                self.assertIs(p.service.store.receive(rival, p.now), True)
            return original(owner, message)

        with patch.object(signer, "sign", competing):
            selected = p.service.reserve(p.now)
        self.assertEqual(len(calls), 2)
        self.assertEqual(selected.range, NUMBER + 1)
        self.assertEqual(p.service.store.live(p.now), {NUMBER: rival, NUMBER + 1: selected})
        self.assertEqual(p.service.reserve(p.now + 1), selected)

    def test_contested_redraw_stays_bounded(self):
        p = self.peer()
        p.window.append(NUMBER + 2)
        signer = p.ticket_assignments.self_signer(CHAIN)
        original = signer.sign
        calls = []
        with patch.object(exp, "ANCHOR", CHAIN):
            rivals = [exp.reservation(NUMBER, CAROL, p.now - 1),
                      exp.reservation(NUMBER + 1, BOB, p.now - 1)]

        def competing(owner, message):
            self.assertLess(len(calls), 2)
            self.assertIs(p.service.store.receive(rivals[len(calls)], p.now), True)
            calls.append(message)
            return original(owner, message)

        with patch.object(signer, "sign", competing):
            with self.assertRaisesRegex(CoreObservationError, "issuer_work_window_unavailable"):
                p.service.reserve(p.now)
        self.assertEqual(len(calls), 2)
        self.assertEqual(p.service.store.live(p.now), {p.range: p for p in rivals})
        self.assertIsNone(p.service.store.held(signer.script, p.now))

    def test_head_change_during_redraw_keeps_only_the_rival(self):
        p = self.peer()
        signer = p.ticket_assignments.self_signer(CHAIN)
        original = signer.sign
        calls = []
        with patch.object(exp, "ANCHOR", CHAIN):
            rival = exp.reservation(NUMBER, CAROL, p.now - 1)

        def competing(owner, message):
            calls.append(message)
            if len(calls) == 1:
                self.assertIs(p.service.store.receive(rival, p.now), True)
            else:
                p.tip = FORK
            return original(owner, message)

        with patch.object(signer, "sign", competing):
            with self.assertRaises(HeadChanged):
                p.service.reserve(p.now)
        self.assertEqual(len(calls), 2)
        self.assertEqual(p.service.store.live(p.now), {NUMBER: rival})
        self.assertIsNone(p.service.store.held(signer.script, p.now))

    def test_delivery_during_signature(self):
        self.stale_selection(lambda p: p.deliver(), next_number=NUMBER + 1)

    def test_delivery_of_slice_during_signature(self):
        self.stale_selection(lambda p: p.deliver(chunks=True), next_number=NUMBER + 1)

    def test_candidate_only_restarts_selection_once(self):
        self.stale_selection(lambda p: p.candidate(), next_number=NUMBER)

    def test_unchanged_candidate_key_does_not_starve(self):
        p = self.peer()
        p.candidate()
        signer = p.ticket_assignments.self_signer(CHAIN)
        original = signer.sign
        def same_candidate(owner, message):
            p.candidate()
            return original(owner, message)
        with patch.object(signer, "sign", same_candidate):
            self.assertEqual(p.local(), NUMBER)

    def test_already_served_light_retry_retains_generation_and_deadline(self):
        p = self.peer()
        with patch.object(exp, "ANCHOR", CHAIN):
            old = exp.reservation(NUMBER, CAROL, p.now)
        posted = dict(head_hash=BLOCK, reservation=old.wire())
        self.assertTrue(p.service.deposit(posted)["kept"])
        p.deliver(fresh=False)
        self.assertTrue(p.service.deposit(posted)["kept"])
        self.assertEqual(p.service.store.held(CAROL, p.now), old)
        self.assertEqual(p.offer()["held"], old.wire())
        self.assertEqual(old.deadline, ISSUE_B + 3600)
