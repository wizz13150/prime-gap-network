"""C02. A cold service must recover signed replies after its first locked read."""
from contextlib import closing
import sqlite3
import unittest
from unittest.mock import patch

from incident_audits_dialogue import block, f
import test_signed_opening_priority as priority
import relay_open_audits as relay


class LockedOpeningRestart(unittest.TestCase):
    def setUp(self):
        t = self.case = priority.SignedOpeningPriority()
        self.addCleanup(t.doCleanups)
        t.setUp()
        # A real, private SQLite file, with the same statement locks as a restarting gateway.
        path = t.folder/"restart.sqlite"
        t.pins[f.AUDITOR] = path
        t.restart()
        t.core.move(4)
        self.opening = t.opening(2, 1)
        t.complete(self.opening)
        self.writer = self.enterContext(closing(sqlite3.connect(path)))

    def restart(self, archived=False):
        t = self.case
        if archived:
            t.core.chain[3] = block(3, "alternative")
            t.core.move(5)
            t.restart().step()
            self.assertEqual(self.writer.execute("SELECT COUNT(*) FROM open_audit_branches").fetchone(),(1,))
            del t.core.chain[3]
        t.core.move(6)
        return t.restart()

    def locked_turn(self,service):
        self.writer.execute("BEGIN EXCLUSIVE")
        try:
            service.step()
        finally:
            self.writer.rollback()
        self.assertFalse(service.openings)
        self.assertFalse(service.receipt_pieces)
        self.assertFalse(self.case.core.checked)

    def verify_return(self,service):
        service.step()
        self.case.assert_qualified(service,self.opening)
        with patch.object(service,"_returning_draws",wraps=service._returning_draws) as scan, \
             patch.object(service,"_recover_answers",wraps=service._recover_answers) as replay:
            service.step()
            scan.assert_not_called()
            replay.assert_not_called()
        self.case.assert_qualified(service,self.opening)
        self.assertEqual(self.writer.execute("SELECT COUNT(*) FROM open_audit_outbox").fetchone(),(2,))

    def test_idle_active_at_restart(self):
        service = self.restart()
        self.locked_turn(service)
        self.verify_return(service)

    def test_idle_archived_at_restart(self):
        service = self.restart(archived=True)
        self.locked_turn(service)
        self.verify_return(service)

    def test_lock_after_returning_branch_lookup(self):
        service = self.restart(archived=True)
        scan = service._returning_draws
        def lock_after_scan(head):
            found = scan(head)
            self.assertEqual(len(found),1)
            self.writer.execute("BEGIN EXCLUSIVE")
            return found
        try:
            with patch.object(service, "_returning_draws", lock_after_scan):
                service.step()
        finally:
            self.writer.rollback()
        self.assertFalse(service.openings)
        self.verify_return(service)

    def test_long_lock_probes_once_per_turn_and_recovers_without_waiting_for_a_block(self):
        service = self.restart(archived=True)
        with patch.object(service,"_returning_draws",wraps=service._returning_draws) as scan, \
             patch.object(service,"_recover_answers",wraps=service._recover_answers) as replay:
            for _ in range(4):
                self.locked_turn(service)
            self.assertEqual((scan.call_count,replay.call_count),(4,0))
        self.verify_return(service)

    def test_lock_across_head_change_does_not_skip_the_blocked_page(self):
        service = self.restart(archived=True)
        self.locked_turn(service)
        self.case.core.move(7)
        self.locked_turn(service)
        self.verify_return(service)

    def test_writer_after_first_of_two_archived_draws_replays_the_same_page(self):
        t = self.case
        t.core.move(8)
        for height in (4,6):
            t.deliver(t.opening(height,height))
        for height in (3,5,7):
            t.core.chain[height] = block(height,"alternative")
        t.core.move(9)
        t.restart().step()
        self.assertEqual(self.writer.execute("SELECT COUNT(*) FROM open_audit_branches").fetchone(),(3,))
        for height in (3,5,7):
            del t.core.chain[height]
        t.core.move(10)
        service = t.restart()
        draw, seen = service.draw, []
        def lock_mid_page(*args):
            result = draw(*args)
            seen.append(args[0])
            if len(seen)==2:
                self.writer.execute("BEGIN EXCLUSIVE")
            return result
        # A third archived draw advances the branch cursor before this page is complete.
        with patch.object(relay,"MAX_OPEN_AUDITS",2):
            try:
                with patch.object(service,"draw",lock_mid_page):
                    service.step()
            finally:
                self.writer.rollback()
            self.assertEqual(seen,[1,3])
            self.assertFalse(service.openings)
            self.verify_return(service)
            self.assertEqual(set(service.openings),{f"{n:064x}" for n in (2,4)})


if __name__=="__main__":
    unittest.main()
