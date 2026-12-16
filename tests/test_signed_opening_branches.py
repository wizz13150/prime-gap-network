"""C02. Preserve off-branch signed evidence without charging the current opening queue."""
import sqlite3
import unittest
from unittest.mock import patch

from incident_audits_dialogue import block, f
from relay_open_audits import (MAX_ASIDE_BEACONS, MAX_OPEN_AUDITS, OpeningKind,
                               SETTLE_DEPTH, _digest, report_wire)
import test_signed_opening_priority as priority


class SignedOpeningBranches(unittest.TestCase):
    def setUp(self):
        self.t = priority.SignedOpeningPriority()
        self.addCleanup(self.t.doCleanups)
        self.t.setUp()
        self.db = sqlite3.connect(self.t.pins[f.AUDITOR])
        self.addCleanup(self.db.close)
        self.assertEqual(self.db.execute("PRAGMA database_list").fetchone()[2], "")

    def fork(self, k):
        t = self.t
        for height in range(2, 260):
            t.core.orphans[t.core.at(height)] = height
            t.core.chain[height] = block(height, f"fork-{k}")
            t.core.orphans.pop(t.core.at(height), None)
        t.core.move(259)
        return [t.opening(h, 1000*k + h) for h in range(2, 258)]

    def admit(self, opening):
        service = self.t.b.open_audits
        self.assertIs(OpeningKind(service).verify(self.t.wire(opening)), True)
        result = service.miner_open(f.OWNER,
            dict(report=report_wire(opening.report), opening=opening.opening, beacon=opening.beacon,
                 nonce=opening.nonce, acknowledgement=opening.acknowledgement))
        self.assertTrue(result['opened'])

    def count(self):
        return self.db.execute('SELECT COUNT(*) FROM open_audit_openings').fetchone()[0]

    def test_sixth_branch_admits_a_fresh_opening_and_returns_to_evicted_signed_pair(self):
        t = self.t
        service = t.b.open_audits
        other_branches = set()
        for branch in range(MAX_ASIDE_BEACONS + 1):
            rows = self.fork(branch)
            self.assertEqual(len(rows), MAX_OPEN_AUDITS)
            service.step()
            if branch == 0:
                preferred, other = sorted((rows[0], t.opening(2, 999)), key=lambda o: _digest(t.wire(o)))
                t.complete(other)
                t.deliver(preferred)
                t.core.preview[preferred.claim] = preferred
                rows = rows[1:]
            else:
                other_branches.update(t.wire(o) for o in rows)
            for opening in rows:
                t.deliver(opening)
            self.assertEqual(len(service.openings), MAX_OPEN_AUDITS)
            self.assertLessEqual(self.count(), MAX_OPEN_AUDITS * (1 + MAX_ASIDE_BEACONS))

        current = self.fork(MAX_ASIDE_BEACONS + 1)
        service.step()
        self.assertEqual(len(service.openings), 0)
        self.assertNotIn(preferred.beacon, service.aside.get(preferred.subject, {}))
        self.admit(current[0])
        self.admit(t.opening(258, 998))
        self.assertFalse(service.answers)
        self.assertFalse(service.receipt_pieces)
        self.assertLessEqual(self.count(), MAX_OPEN_AUDITS * (1 + MAX_ASIDE_BEACONS))

        self.fork(0)
        t.core.move(260)
        service = t.restart()
        decoded = []
        parse = OpeningKind._opening
        def observed(kind, data):
            if data in other_branches:
                decoded.append(data)
            return parse(kind, data)
        with patch.object(OpeningKind, "_opening", observed):
            service.step()
        self.assertEqual(len(decoded), 0, "Off-branch payloads must stay out of the replay window")
        t.assert_qualified(service, preferred)
        with patch.object(service, "_recover_answers", wraps=service._recover_answers) as replay:
            service.step()
            replay.assert_not_called()

    def test_cold_restart_reclaims_a_full_v2_journal_of_invalidated_beacons(self):
        t = self.t
        # A new process receives its current branch before the first step,
        # so the old branches are not in its in-memory aside collection.
        for branch in range(MAX_ASIDE_BEACONS + 1):
            rows = self.fork(branch)
            t.restart()
            for opening in rows:
                t.deliver(opening)
        self.assertEqual(self.count(), MAX_OPEN_AUDITS * (1 + MAX_ASIDE_BEACONS))
        current = self.fork(MAX_ASIDE_BEACONS + 1)
        service = t.restart()
        service.step()
        self.assertEqual(len(service.openings), 0)
        self.admit(current[0])
        with patch.object(service, "_recover_answers", wraps=service._recover_answers) as replay:
            service.step()
            replay.assert_not_called()
        t.core.move(260 + SETTLE_DEPTH)
        service.step()
        self.admit(t.opening(258, 999))

    def test_busy_startup_does_not_replace_preferred_nonce_with_a_late_duplicate(self):
        t = self.t
        t.core.move(4)
        preferred, former = sorted((t.opening(2, 1), t.opening(2, 2)), key=lambda o: _digest(t.wire(o)))
        t.complete(former)
        t.deliver(preferred)
        t.core.preview[preferred.claim] = preferred
        service = t.restart()
        t.core.move(5)
        self.db.execute("BEGIN EXCLUSIVE")
        try:
            t.deliver(former)
        finally:
            self.db.rollback()
        service.step()
        t.assert_qualified(service, preferred)
        saved, = self.db.execute("SELECT opening FROM open_audit_openings WHERE subject=?",
                                 (preferred.subject,)).fetchone()
        self.assertEqual(saved, t.wire(preferred))
        reboot = t.restart()
        t.core.move(6)
        reboot.step()
        t.assert_qualified(reboot, preferred)

    def test_only_depth_confirmed_settlement_retires_off_branch_bytes_and_answers(self):
        t = self.t
        t.core.move(4)
        opening = t.opening(2, 1)
        t.complete(opening)
        subject = opening.subject
        t.core.chain[3] = block(3, 'alternative')
        t.core.move(5)
        service = t.b.open_audits
        service.step()
        self.assertNotIn(subject, service.openings)
        self.admit(t.opening(2, 2))

        def evidence():
            tables = {r[0] for r in self.db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            return tuple(self.db.execute("SELECT COUNT(*) FROM " + table +
                                         " WHERE subject=?", (subject,)).fetchone()[0] if table in tables else 0
                         for table in ("open_audit_branches", "open_audit_openings", "open_audit_outbox"))

        self.assertEqual(evidence(), (1, 1, 2))
        t.core.settled.add(subject)
        t.core.move(6)
        service.step()
        self.assertEqual(evidence(), (1, 1, 2))
        del t.core.chain[3]
        t.core.settled.clear()
        t.core.move(7)
        service = t.restart()
        service.step()
        t.assert_qualified(service, opening)
        t.core.settled.add(subject)
        for depth in (0, SETTLE_DEPTH - 1, SETTLE_DEPTH):
            t.core.move(8 + depth)
            service.step()
            self.assertIsNone(service.collect())
            self.assertEqual(evidence(), (2, 0, 2) if depth < SETTLE_DEPTH else (0, 0, 0))

    def test_locked_replay_waits_for_a_new_head_and_preserves_preferred_nonce(self):
        t = self.t
        t.core.move(4)
        preferred, former = sorted((t.opening(2, 1), t.opening(2, 2)), key=lambda o: _digest(t.wire(o)))
        t.complete(former)
        t.deliver(preferred)
        t.core.preview[preferred.claim] = preferred
        service = t.restart()
        t.core.move(5)
        self.db.execute("BEGIN EXCLUSIVE")
        try:
            t.deliver(former)
            service.step()
            with patch.object(service, "_recover_answers", wraps=service._recover_answers) as replay:
                service.step()
                service.step()
                replay.assert_not_called()
        finally:
            self.db.rollback()
        t.core.move(6)
        service.step()
        t.assert_qualified(service, preferred)

    def test_orphan_beacons_without_any_replacement_draw_leave_the_active_window(self):
        t = self.t
        original = self.fork(0)
        for opening in original:
            t.deliver(opening)
        service = t.b.open_audits
        service.step()
        for h in range(2, 260):
            t.core.orphans[t.core.at(h)] = h
            t.core.chain[h] = block(h, 'empty-fork')
        t.core.move(260)
        service.step()
        self.assertEqual(len(service.openings), 0)
        self.assertEqual(self.count(), 0)
        self.admit(t.opening(258, 3))
        t.core.orphans.clear()
        t.core.orphans[t.core.at(259)] = 259
        self.fork(0)
        t.core.move(261)
        service = t.restart()
        service.step()
        self.assertEqual(set(service.openings), {o.subject for o in original})

    def test_returning_duplicate_cannot_replace_the_preferred_archived_nonce(self):
        t = self.t
        t.core.move(4)
        preferred, former = sorted((t.opening(2, 1), t.opening(2, 2)), key=lambda o: _digest(t.wire(o)))
        t.complete(former)
        t.deliver(preferred)
        t.core.preview[preferred.claim] = preferred
        t.core.chain[3] = block(3, 'alternative')
        t.core.move(5)
        t.b.open_audits.step()
        service = t.restart()
        t.core.move(6)
        service.step()
        self.assertNotIn(preferred.subject, service.openings)
        del t.core.chain[3]
        t.core.move(7)
        t.deliver(former)
        service.step()
        t.assert_qualified(service, preferred)

    def test_unlock_between_read_and_delivery_cannot_overwrite_the_preferred_nonce(self):
        t = self.t
        t.core.move(4)
        preferred, former = sorted((t.opening(2, 1), t.opening(2, 2)), key=lambda o: _digest(t.wire(o)))
        t.complete(former)
        t.deliver(preferred)
        t.core.preview[preferred.claim] = preferred
        service = t.restart()
        t.core.move(5)
        read = service._recover_answers

        def release_after_read(*args, **kwargs):
            try:
                return read(*args, **kwargs)
            finally:
                self.db.rollback()

        self.db.execute("BEGIN EXCLUSIVE")
        with patch.object(service, "_recover_answers", side_effect=release_after_read):
            t.deliver(former)
        service.step()
        t.assert_qualified(service, preferred)
        saved, = self.db.execute("SELECT opening FROM open_audit_openings WHERE subject=?",
                                 (preferred.subject,)).fetchone()
        self.assertEqual(saved, t.wire(preferred))
