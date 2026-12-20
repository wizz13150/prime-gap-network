"""Alex, 20 Dec 2026: lighten the nodes without losing a function. Bench zero-doublon44 (WIZZ): a node asked its Core for
the head 250 to 340 times a minute, 250 of them only to list its own announcements every two seconds."""
from pathlib import Path
import sys
import threading
import time
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/engine/gold"), str(ROOT / "src/engine/runtime_host"), str(ROOT / "src/protocol"),
                str(ROOT / "tests")]

import light_gateway
from light_gateway import LightGateway
from neighbour_relay import NeighbourRelay
from native_work_transport import ReplyRouter
from test_neighbour_relay import FakeCore


class Node(LightGateway):
    def __init__(self):
        self.genesis, self.genesis_work, self.tip, self.asked = "0" * 64, False, "a" * 64, []

    def _call(self, method, args=None):
        self.asked.append(method)
        return dict(bestblockhash=self.tip, blocks=7, headers=7, initialblockdownload=False)


class Kind:
    """A kind of piece whose list begins by the head, then checks it again before it writes."""

    def __init__(self, name, node, between=lambda: None):
        self.name, self.node, self.between, self.heads = name, node, between, []

    def pieces(self):
        first = self.node._head()
        self.between()
        self.heads.append((first["head_hash"], self.node._head()["head_hash"]))
        yield from ()


class SweepHead(unittest.TestCase):
    def setUp(self):
        self.node = Node()
        self.relay = NeighbourRelay(FakeCore(), ReplyRouter(FakeCore()), lambda: None, sweep_head=self.node.sweep_head)

    def add(self, count, **options):
        return [self.relay.add_kind(Kind(f"kind{i}", self.node, **options)) for i in range(count)]

    def test_a_sweep_reads_the_head_once_to_open_its_lists(self):
        self.add(7)
        self.relay.publish_kinds()
        self.assertEqual(self.relay.stats["errors"], 0)
        self.assertEqual(len(self.node.asked), 1 + 7)  # one opening for all, and every check before a write

    def test_a_check_inside_a_list_still_sees_a_block_that_came_meanwhile(self):
        kind, = self.add(1, between=lambda: setattr(self.node, "tip", "b" * 64))
        self.relay.publish_kinds()
        self.assertEqual(kind.heads, [("a" * 64, "b" * 64)])

    def test_a_list_after_the_delay_reads_the_head_again(self):
        first, second = self.add(2)
        first.between = lambda: (setattr(self.node, "tip", "b" * 64), time.sleep(0.06))
        with mock.patch.object(light_gateway, "SWEEP_HEAD_SECONDS", 0.05):
            self.relay.publish_kinds()
        self.assertEqual(second.heads, [("b" * 64, "b" * 64)])

    def test_outside_a_sweep_every_reading_asks_core(self):
        self.add(1)
        self.relay.publish_kinds()
        self.node.tip = "c" * 64
        self.assertEqual(self.node._head()["head_hash"], "c" * 64)
        with self.node.sweep_head():  # another thread, another node: never this sweep's head
            seen = []
            thread = threading.Thread(target=lambda: seen.append(self.node._head()["head_hash"]))
            self.node.tip = "d" * 64
            thread.start()
            thread.join()
            self.assertEqual(seen, ["d" * 64])
            self.assertEqual(Node()._head()["head_hash"], "a" * 64)

    def test_a_node_that_is_not_ready_is_asked_again(self):
        self.add(3)
        ready, self.node._call = self.node._call, lambda method, args=None: (
            self.node.asked.append(method), dict(bestblockhash="a" * 64, blocks=7, headers=9, initialblockdownload=False))[1]
        self.relay.publish_kinds()
        self.assertEqual(len(self.node.asked), 6)


if __name__ == "__main__":
    unittest.main()
