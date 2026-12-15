"""C14 — intent accepted by Core immediately before the process exits."""
from incident_gold_publications import Publications


class Interrupted(Publications):
    def test_crash_recover_without_resubmit_then_orphan(self):
        self.ticket(14, 2)
        self.assertEqual(self.publish(), "pending_gold")
        self.crash = 2
        with self.assertRaisesRegex(OSError, "after acceptance"):
            self.publish()
        self.assertEqual(len(self.blocks), 2)
        self.restart()
        self.assertEqual(self.publish(), "accepted")
        self.assertEqual(len(self.blocks), 2)
        self.heights.pop(2)
        self.restart()
        self.assertEqual(self.publish(), "accepted")
        self.assertEqual(len(self.blocks), 3)
        self.verify_catalogue()
