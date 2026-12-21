"""One draw per report on every node, answered or not (bench zero-doublon54, WIZZ, 21 Dec 2026).

Ticket 61 was finished at block 15 and drawn there by every node. Block 16 held it 13 s later. A node that had seen
an answer or a take on that draw kept it; a node that had seen none used Core's draw of block 16 instead. Two doors
handed the same report on two draws: E13 answered the second, B and E17 the first, E13's answer was dropped and its
audit computed again by E17. The draw a report had before its block, while the block can still settle it, is now the
one every node that saw it keeps.
"""
import unittest

import test_prior_audits_shown as shown
from test_prior_audits_shown import m


class OneDrawPerReport(shown.Bench):
    def jobs_beacons(self, node):
        return {job.draw.beacon for job, _ in node.service.autonomous.jobs.values()}

    def test_a_block_keeps_the_draw_nobody_answered_yet(self):
        wizz, alex = self.node(1), self.node(2)
        wizz.service.step(), alex.service.step()  # both draw the finished reports on their tip
        self.assertTrue(wizz.service.autonomous.prior and alex.service.autonomous.prior)
        self.blocks[m.HEIGHT] = m.BLOCK
        wizz.height = alex.height = m.HEIGHT
        wizz.service.step(), alex.service.step()
        self.assertEqual(len(alex.service.autonomous.jobs), shown.TICKETS)
        self.assertEqual(self.jobs_beacons(alex), {m.PARENT}, "the draw before the block, not Core's of the block")
        self.assertEqual(self.jobs_beacons(wizz), self.jobs_beacons(alex), "the same draw on both nodes")

    def test_one_node_answered_the_other_did_not_both_keep_the_same_draw(self):
        wizz, alex = self.node(1), self.node(2)
        wizz.service.step(), alex.service.step()
        self.work(wizz, rounds=1)  # wizz's miner answers some audits; alex has seen none of them
        self.blocks[m.HEIGHT] = m.BLOCK
        wizz.height = alex.height = m.HEIGHT
        wizz.service.step(), alex.service.step()
        self.assertEqual(self.jobs_beacons(wizz), {m.PARENT})
        self.assertEqual(self.jobs_beacons(alex), {m.PARENT}, "no second draw for a report")

    def test_a_node_that_never_saw_the_report_before_its_block_uses_cores_draw(self):
        wizz, alex = self.node(1), self.node(2, finished=False)
        wizz.service.step(), alex.service.step()
        self.blocks[m.HEIGHT] = m.BLOCK
        wizz.height = alex.height = m.HEIGHT
        alex.service.step()
        self.assertEqual(self.jobs_beacons(alex), {m.BLOCK}, "nothing before the block: Core's draw, as before")


if __name__ == "__main__":
    unittest.main()
