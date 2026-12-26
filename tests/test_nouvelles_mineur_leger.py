"""A new block reaches a Light Miner through its own gateway without a status question.

Bench zero-doublon60 (WIZZ, 21 Dec 2026): the Light Miner's gateway answered "capability_unavailable" to status-next.
Each of the 25 miners asked once, gave up, and asked /v1/status before every step: 26,247 of their 45,124 requests.
All is real here (TLS, the P2P link, the full node's frames) but the full node's Core.
"""

from http.client import HTTPSConnection
from pathlib import Path
import shutil
import socket
import ssl
import subprocess
import sys
from threading import Thread
from time import monotonic, sleep
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_light_miner_peer_doors as doors
import gold_gateway_server as gs
import light_frames
import light_local_gateway as local
import light_work_client
from light_work_client import LightWorkClient

OLD, NEW = "aa" * 32, "bb" * 32
OPENSSL = shutil.which("openssl")


@unittest.skipIf(OPENSSL is None, "openssl is needed for a test certificate")
class NewsReachTheLightMiner(doors.PeerCase):

    def start(self, *, push=True):
        self.enterContext(mock.patch.object(light_work_client, "HTTPSConnection", HTTPSConnection))  # the real TLS
        node = self.node()
        self.asked = []  # the routes the full node was asked
        node.head = OLD
        genuine = node.status

        def status():
            value = dict(genuine(), head_hash=node.head, ready=True)
            return dict(value, status_next=True) if push else value
        node.status = status
        collect = light_frames.LightPeers._collect

        def seen(lights, key, route, *rest):
            self.asked.append(route)
            return collect(lights, key, route, *rest)
        self.enterContext(mock.patch.object(light_frames.LightPeers, "_collect", seen))
        if push:
            node.head_room = node.server.head_room = gs._HeadRoom(node.server, node)
        finder = self.finder(node)
        finder.start()
        self.assertTrue(finder.found.wait(5))
        certificate, key, config = (self.folder / name for name in ("c.pem", "k.pem", "openssl.cnf"))
        config.write_text("[req]\ndistinguished_name=dn\nx509_extensions=v3\nprompt=no\n[dn]\nCN=127.0.0.1\n"
                          "[v3]\nsubjectAltName=IP:127.0.0.1\n", encoding="ascii")
        subprocess.run([OPENSSL, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-config", str(config),
                        "-keyout", str(key), "-out", str(certificate)], check=True, capture_output=True, timeout=30)
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(certificate, key)
        server = local.LightLocalServer(local.RemoteGateway(finder), tls)
        thread = Thread(target=server.serve_forever, kwargs={"poll_interval": .05}, daemon=True)
        thread.start()
        self.addCleanup(thread.join, 5)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return node, server, lambda: LightWorkClient(f"https://127.0.0.1:{server.server_port}", doors.CHAIN, doors.PIN,
                                                     ca_file=str(certificate))

    def ask(self, client):
        return client._exchange("GET", "/v1/status", "PGN_LIGHT_STATUS_V1")

    def wait(self, condition, seconds=5):
        until = monotonic() + seconds
        while not condition() and monotonic() < until:
            sleep(.01)
        self.assertTrue(condition())

    def test_a_new_block_is_pushed_to_every_program_of_the_miner(self):
        node, server, client = self.start()
        cards = [client(), client()]  # two cards: two programs, one question to the full node
        for card in cards:
            self.assertEqual(self.ask(card)["head_hash"], OLD)
        self.wait(lambda: light_frames.STATUS_NEXT in self.asked)
        sleep(.5)
        self.asked.clear()
        looked = monotonic()
        for _ in range(200):
            for card in cards:
                self.ask(card)
        # The one question that waits for the next block is asked again every HEAD_HOLD_SECONDS: on a slow computer that may fall here.
        self.assertEqual([route for route in self.asked if route != light_frames.STATUS_NEXT], [],
                         "400 looks at the status, not one question to the full node")
        self.assertLessEqual(len(self.asked), (monotonic() - looked) / gs.HEAD_HOLD_SECONDS + 1)
        self.assertLessEqual(len(node.light_peers._heads), 1)
        node.head, began = NEW, monotonic()
        for wake in list(node.tip_listeners):
            wake()
        for card in cards:
            self.assertTrue(card.wait_head_move(0, 3), "the block wakes the card")
            self.assertEqual(self.ask(card)["head_hash"], NEW)
        self.assertLess(monotonic() - began, 1.0)

    def test_the_question_stays_open_and_leaves_the_three_others_free(self):
        node, server, client = self.start()
        self.wait(lambda: node.light_peers._heads)
        began, finder = monotonic(), server.gateway.finder
        self.assertEqual(finder.ask("/v1/status")[0], 200)
        self.assertLess(monotonic() - began, 1.0)
        sleep(gs.HEAD_HOLD_SECONDS * 2 + .5)
        self.assertLessEqual(self.asked.count(light_frames.STATUS_NEXT), 4, "one question every 4 s")
        self.assertLessEqual(self.asked.count("/v1/status"), 3)

    def test_a_block_after_a_silence_is_still_pushed(self):
        """The push must live on after its first answer: in the bench it died there, on every miner."""
        node, server, client = self.start()
        card = client()
        self.ask(card)
        sleep(gs.HEAD_HOLD_SECONDS + 1)
        node.head = NEW
        for wake in list(node.tip_listeners):
            wake()
        self.assertTrue(card.wait_head_move(0, 2))
        self.assertEqual(self.ask(card)["head_hash"], NEW)

    def test_an_older_full_node_is_asked_as_before(self):
        node, server, client = self.start(push=False)
        card = client()
        self.assertEqual(self.ask(card)["head_hash"], OLD)
        node.head = NEW
        self.assertEqual(self.ask(card)["head_hash"], NEW)
        self.assertNotIn(light_frames.STATUS_NEXT, self.asked)

    def test_a_second_horizon_on_the_usual_port_takes_another_one(self):
        node, server, client = self.start()
        with socket.socket() as taken:
            taken.bind(("127.0.0.1", 0))
            taken.listen()
            port = taken.getsockname()[1]
            other = local.bind(server.gateway, server.tls, port)
            self.addCleanup(other.server_close)
            self.assertNotEqual(other.server_port, port)


def load_tests(loader, tests, pattern):
    return loader.loadTestsFromTestCase(NewsReachTheLightMiner)


if __name__ == "__main__":
    unittest.main()
