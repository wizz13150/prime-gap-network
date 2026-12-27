"""A full node that opens hands out no ticket before it has the blocks of its neighbours."""
import unittest
from unittest.mock import patch

import light_gateway
from light_gateway import LightGateway

GENESIS = "5" * 64


class Node:
    def __init__(self, height, neighbours):
        self.height, self.neighbours, self.asked, self.heard = height, neighbours, 0, 1000

    def call(self, method, args=None):
        if method == "getpeerinfo":
            self.asked += 1
            return [{"id": 1} if blocks is None else {"id": 1, "pgn_announced_height": blocks, "lastrecv": self.heard}
                    for blocks in self.neighbours]
        assert method == "getblockchaininfo"
        return dict(bestblockhash=f"{self.height:064x}", blocks=self.height, headers=self.height, initialblockdownload=False)


class Opening(unittest.TestCase):
    def setUp(self):
        self.now = 1000.0
        clock = patch.object(light_gateway, "monotonic", lambda: self.now)
        clock.start()
        self.addCleanup(clock.stop)
        self.date = 1000.0
        date = patch.object(light_gateway, "time", lambda: self.date)
        date.start()
        self.addCleanup(date.stop)

    def gateway(self, node, neighbours=True):
        gateway = LightGateway(node, GENESIS)
        gateway.opens_with_neighbours = neighbours
        return gateway

    def ready(self, gateway):
        return gateway._read_head()["ready"]

    def test_a_computer_back_after_the_night_waits_for_the_blocks_of_the_night(self):
        node = Node(965, [])
        gateway = self.gateway(node)
        self.assertFalse(self.ready(gateway))   # nobody has answered yet
        for silent in ([None], [-1], [1000, -1, -1], [1000, 965]):  # connected, silent, or as late as this one
            node.neighbours = silent
            self.assertFalse(self.ready(gateway), silent)
        node.neighbours = [1000]
        for node.height in range(965, 999, 2):  # one minute of blocks: longer than the wait of a node alone
            self.now += 4
            self.assertFalse(self.ready(gateway), node.height)
        node.height = 1000
        self.assertTrue(self.ready(gateway))

    def test_a_node_level_with_its_first_neighbour_opens_at_once_and_asks_no_more(self):
        node = Node(1000, [1000])
        gateway = self.gateway(node)
        self.assertTrue(self.ready(gateway))
        node.neighbours = [1005]
        self.assertTrue(self.ready(gateway))
        self.assertEqual(node.asked, 1)

    def test_a_block_that_arrives_meanwhile_is_not_a_delay(self):
        self.assertTrue(self.ready(self.gateway(Node(1000, [1001]))))

    def test_a_node_alone_or_told_of_blocks_that_never_come_still_opens(self):
        for neighbours in ([], [None], [4000]):
            with self.subTest(neighbours=neighbours):
                self.now = 1000.0
                gateway = self.gateway(Node(1000, neighbours))
                self.assertFalse(self.ready(gateway))
                self.now += light_gateway.OPENING_SECONDS
                self.assertTrue(self.ready(gateway))

    def test_a_network_that_comes_late_is_still_waited_for(self):
        node = Node(965, [])
        gateway = self.gateway(node)
        self.assertFalse(self.ready(gateway))
        self.now += light_gateway.OPENING_SECONDS
        self.assertTrue(self.ready(gateway))    # alone: it works
        node.height = 966
        self.assertTrue(self.ready(gateway))    # its own block stops nothing
        node.neighbours = [1000, 1000]
        self.assertFalse(self.ready(gateway))
        node.height = 1000
        self.assertTrue(self.ready(gateway))

    def test_a_core_that_lost_its_last_blocks_opens_again(self):
        node = Node(1000, [1000])
        gateway = self.gateway(node)
        self.assertTrue(self.ready(gateway))
        node.height = 990
        self.assertFalse(self.ready(gateway))
        node.height = 1000
        self.assertTrue(self.ready(gateway))

    def test_a_computer_that_slept_asks_again_and_believes_no_old_word(self):
        node = Node(965, [965, 965])
        gateway = self.gateway(node)
        self.assertTrue(self.ready(gateway))
        self.date += 8 * 3600                   # the night, its programs asleep with it
        self.assertFalse(self.ready(gateway))   # what its neighbours said last evening
        self.date += 1
        node.heard, node.neighbours = self.date, [1000, 1000]
        self.assertFalse(self.ready(gateway))
        node.height = 1000
        self.assertTrue(self.ready(gateway))

    def test_each_opening_has_its_own_time(self):
        node = Node(965, [])
        gateway = self.gateway(node)
        self.assertIsNone(gateway.opened_at)
        self.ready(gateway)
        self.assertIsNone(gateway.opened_at)
        self.now, node.neighbours = 1003.0, [965]
        self.ready(gateway)
        self.now = 1009.0
        self.ready(gateway)
        self.assertEqual(gateway.opened_at, 1003.0)
        self.date += 3600                        # asleep, then level at the first reading
        self.now, node.heard = 1012.0, self.date
        self.assertTrue(self.ready(gateway))
        self.assertEqual(gateway.opened_at, 1012.0)
        self.assertEqual(self.gateway(node, neighbours=False).opened_at, 0.0)

    def test_a_neighbour_ahead_that_comes_and_goes_holds_nobody(self):
        node = Node(1000, [1200])
        gateway = self.gateway(node)
        answers = []
        for second in range(0, 60, 5):
            node.neighbours = [1200] if second // 10 % 2 == 0 else []
            answers.append(self.ready(gateway))
            self.now += 5
        self.assertFalse(answers[0])
        self.assertTrue(all(answers[4:]), answers)

    def test_one_liar_among_honest_neighbours_holds_nobody(self):
        self.assertTrue(self.ready(self.gateway(Node(1000, [4000, 1000, 1000]))))

    def test_other_gateways_ask_nothing(self):
        node = Node(1000, [])
        self.assertTrue(self.ready(self.gateway(node, neighbours=False)))
        self.assertEqual(node.asked, 0)


if __name__ == "__main__":
    unittest.main()
