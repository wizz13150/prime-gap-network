"""A Light Miner reads the network index from its full node, over the peer link it already has (Beta 136).

The full nodes are the real gateway code behind the stand-in Core of test_light_miner_peer_doors; the Light Miner is
the real finder and its real local gateway. No new connection: the route travels in the Light Miner's own messages,
and its question takes no slot of the node's miner. Its own place is in the node's announcement.
"""
from pathlib import Path
import sys
from types import MethodType
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_light_miner_peer_doors as peers  # noqa: E402  (full nodes over a stand-in Core, a real Light Miner)
import test_network_index as index_test  # noqa: E402
import gold_gateway_server  # noqa: E402
from node_load import NodeLoadService  # noqa: E402
from service_load import ServiceLoad  # noqa: E402

base = peers.base


class NetworkIndexOverPeerLinks(peers.PeerCase):
    def indexed(self, node, owner, wall):
        """What GoldGatewayServer._add_network_index sets on a full node, with a stand-in signature."""
        load = ServiceLoad()
        node.light_peers.load = node.server.load = load
        load.place("light", node.light_peers.in_use)
        signer = index_test.FakeSigner()
        node.node_loads = NodeLoadService(base.CHAIN, owner, signer.sign, signer.verify, load, wall=wall)
        # The stand-in gateway is not a GoldGateway: it gets the real route method.
        node.network_index = MethodType(gold_gateway_server.GoldGateway.network_index, node)
        return node.node_loads

    def test_the_light_miner_reads_the_index_of_its_full_node(self):
        wall = index_test.Clock(1_700_000_000.0)
        first, second = self.node("first"), self.node("second")
        mine = self.indexed(first, "0014" + "11" * 20, wall)
        other = self.indexed(second, "0014" + "22" * 20, wall)
        mine.receive(other.announcement())  # what the neighbour relay carries between them
        finder = self.finder(first)
        finder.start()
        port, _ = self.local(finder)
        self.assertTrue(finder.found.wait(5))
        workers = (first.server.slots._value, len(first.core.call("getpgnworkpeers")))
        status, value = base.door_base.get(port, "/v1/network-index")
        self.assertEqual(status, 200)
        self.assertEqual((value["schema"], value["genesis"]), ("PGN_LIGHT_NETWORK_INDEX_V1", base.CHAIN))
        index = value["index"]
        # The second node is not proven (no chain read here): only this node counts, so the word is unknown.
        self.assertEqual((index["state"], index["coverage"]), ("unknown", {"proven": 1, "declared": 1, "known": 2}))
        self.assertEqual(index["nodes"][0]["places"]["light"], [1, 13],
                         "the Light Miner holds one place here, and twelve more are always offered")
        self.assertEqual((first.server.slots._value, len(first.core.call("getpgnworkpeers"))), workers,
                         "no slot of the node's miner and no new connection")

    def test_a_full_node_without_the_index_says_so(self):
        node = self.node()  # an engine before Beta 136 has no network_index operation
        finder = self.finder(node)
        finder.start()
        port, _ = self.local(finder)
        self.assertTrue(finder.found.wait(5))
        status, value = base.door_base.get(port, "/v1/network-index")
        # Horizon reads a 404 as "older full node" and shows Unknown, never an error (HorizonLightStatus.readNetworkIndex).
        self.assertEqual(status, 404)

    def test_a_beta_134_home_that_does_not_know_the_route_is_kept(self):
        # Beta 134 refuses the route itself (frame status 404, "unknown_route"), before any operation: the Light Miner
        # reads it as "older full node" and keeps this home; reading it every minute never moves it to its spare.
        import light_frames
        node = self.node()
        finder = self.finder(node)
        finder.start()
        port, _ = self.local(finder)
        self.assertTrue(finder.found.wait(5))
        home = finder.home(1)
        older = light_frames.LIGHT_MINER_ROUTES - {"/v1/network-index"}
        original, light_frames.LIGHT_MINER_ROUTES = light_frames.LIGHT_MINER_ROUTES, older
        try:
            answers = [base.door_base.get(port, "/v1/network-index") for _ in range(4)]
        finally:
            light_frames.LIGHT_MINER_ROUTES = original
        self.assertEqual([status for status, _ in answers], [404] * 4)
        self.assertIs(finder.home(1), home)
        self.assertEqual(base.door_base.get(port, "/v1/status")[0], 200)


if __name__ == "__main__":
    unittest.main()
