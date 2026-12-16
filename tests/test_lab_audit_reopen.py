"""Two valid prepared cycles must not reserve each other's open positions forever."""
import unittest

import test_lab_audit_unavailable as availability


class ReopenedLabAudit(unittest.TestCase):
    def test_partial_reopening_does_not_make_both_regular_lanes_defer(self):
        # Exercise the same RPC with independently signed lanes, without threads.
        harness = availability.LabAuditAvailability(
            "test_second_actor_absence_is_observed_before_first_actor_can_request_more")
        self.addCleanup(harness.doCleanups)
        harness.setUp()
        journal = harness.flow.cycles
        first = harness.request
        journal.attach(first, 1, dict(stage="assigned", request="2"*64, slot=0, attempt=0))
        journal.published(first, 1, "2"*64, 0, 0, "4"*64)
        self.assertTrue(journal.may_search(first))

        # Second prepared cycle has its first commitment. Its second lane still needs a turn.
        successor = dict(harness.work, request_id="e"*64, ticket="f"*64,
                         ticket_number=str(int(harness.work["ticket_number"]) + 1),
                         start=str(int(harness.work["start"]) + 200000000000000))
        second = successor["request_id"]
        journal.prepare(successor)
        journal.attach(second, 0, dict(stage="assigned", request="3"*64, slot=0, attempt=0))
        journal.published(second, 0, "3"*64, 0, 0, "5"*64)

        # Only the retained journal boundary is exercised. No live reorg is asserted here.
        journal.reopen_audit(first, 0, "b"*64, 0, 0, "c"*64)
        journal.retire_assignment(first, 0, "b"*64, 0, 0)
        self.assertEqual(harness.flow.pending_audit(0), first)
        self.assertEqual(harness.flow.pending_audit(1), second)
        self.assertFalse(journal.may_search(first) or journal.may_search(second))

        for position in (0, 1):
            with self.subTest(position=position):
                harness.turn(position)
        self.assertEqual(harness.requests, harness.actors)
        self.assertTrue(journal.may_search(first) and journal.may_search(second))
        for key, regular in ((first, 1), (second, 0)):
            tasks = journal.snapshot(key)["audits"]
            self.assertEqual(tasks[regular]["stage"], "committed")
            self.assertEqual(tasks[1-regular]["stage"], "unavailable")


if __name__ == "__main__":
    unittest.main()
