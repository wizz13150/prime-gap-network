"""A66 — one ticket, three distinct discoveries, replay then branch replacement."""
from incident_gold_publications import Publications


class ThreeGold(Publications):
    def test_three_distinct_rewards_survive_replay_and_replacement(self):
        self.ticket(66)
        self.assertEqual([self.publish() for _ in range(3)], ["pending_gold"] * 2 + ["accepted"])
        self.assertEqual(self.publish(), "accepted")
        self.assertEqual(len(self.blocks), 3)
        lost = self.heights.pop(3)
        self.assertEqual(len(self.active_receipts()), 2)
        self.restart()
        self.assertEqual(self.publish(), "accepted")
        self.assertEqual(self.blocks[lost], self.blocks[self.heights[4]])
        self.verify_catalogue()
        self.assertEqual(len(self.blocks), 4)
