"""A290 — H68, H79, H80. Only amounts in simulated Core templates are inputs."""
from incident_gold_publications import Publications, COIN


class Robert290(Publications):
    def test_first_reward_then_two_more_without_ticket_256(self):
        self.ticket(290)
        self.height = 68
        self.assertEqual(self.publish(), "pending_gold")
        self.assertEqual(list(self.active_receipts()), [68])
        self.height = 78
        self.assertEqual(self.publish(), "pending_gold")
        self.heights[78] = "competing-block-ticket-256"
        self.assertEqual(list(self.active_receipts()), [68])
        self.restart()
        self.assertEqual(self.publish(), "pending_gold")
        self.assertEqual(self.publish(), "accepted")
        self.verify_catalogue()
        receipts = self.active_receipts()
        self.assertEqual(sorted(receipts), [68, 79, 80])
        self.assertEqual(sum(int(x["winner_atomic"]) for x in receipts.values()), 513 * COIN)
