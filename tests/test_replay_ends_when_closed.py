"""A miner's round replays its saved ticket until the ticket is settled. When the ticket's Gold is already in a
block but its audits are not finished, Core refuses the replay (the range is closed): the round must end then,
or the miner gets no new ticket until the hour of the old one is over.

Real store and service of the shared fixture; Core is simulated by test_settled_draw."""
import unittest

import test_expired_self_reports as expiry
import test_settled_draw as draw

FIRST = draw.FIRST


class ReplayEnds(unittest.TestCase):
    setUp = expiry.Expiry.setUp
    restart = expiry.Expiry.restart

    def test_a_replay_ends_once_core_closes_its_range(self):
        draw.SettledRanges.core(self, "lowest_unsearched")
        number = FIRST + 5
        self.assertFalse(self.service.replay_settled(self.g.tip, number), "an open range keeps its replay")
        self.closed.add(number)
        self.assertTrue(self.service.replay_settled(self.g.tip, number), "a closed range ends the replay")

    def test_a_settled_range_still_ends_the_replay(self):
        draw.SettledRanges.core(self, "lowest_unsearched")
        self.assertTrue(self.service.replay_settled(self.g.tip, FIRST))


if __name__ == "__main__":
    unittest.main()
