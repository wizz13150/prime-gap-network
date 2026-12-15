"""C15 — the strongest record fails, then the live target temporarily rises."""
from incident_gold_publications import Publications


class TargetChange(Publications):
    def test_failure_does_not_starve_next_or_retire_issued_gold(self):
        self.ticket(15, 2)
        self.reject = "template obsolete"
        with self.assertRaisesRegex(RuntimeError, self.reject):
            self.publish()
        self.reject = None
        self.restart()
        self.assertEqual(self.publish(), "pending_gold")
        self.assertEqual(self.starts, [x["lower_prime"] for x in self.records])
        self.target = 50
        self.assertEqual(self.publish(), "pending_gold")
        self.assertEqual(len(self.blocks), 1)
        self.target = 28
        self.assertEqual(self.publish(), "accepted")
        self.verify_catalogue()
