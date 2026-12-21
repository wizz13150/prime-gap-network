"""Bench zero-doublon64 (21 Dec 2026): the root causes of its pauses, refusals and of its one double, replayed."""
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import socket
import struct
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_oui_du_responsable as yes

import light_peer_client as peers  # noqa: E402

ar, m, once = yes.ar, yes.m, yes.once
GENESIS = "23a5458ef0b8cfadbc7071db6de3a7c1c5aacb43d8c7f21c97c8ce2ae32c5be1"


class TheAddressBook(unittest.TestCase):

    def test_one_failure_never_drops_a_node(self):
        """E25 kept one node of four, and stopped for 192 s when that one was cut."""
        with tempfile.TemporaryDirectory() as folder:
            book = peers.AddressBook(Path(folder) / "nodes.json", GENESIS)
            nodes = [("127.0.0.1", port) for port in (1, 2, 3)]
            book.learn(nodes, private=True)
            for _ in range(peers.FORGET_AFTER - 1):
                book.forget(nodes[:1])
            self.assertEqual(set(book.nodes()), set(nodes))
            self.assertEqual(book.nodes()[-1], nodes[0], "tried last")
            book.forget(nodes[:1])
            self.assertEqual(set(book.nodes()), set(nodes[1:]))

    def test_a_node_that_served_is_kept_and_its_failures_start_again(self):
        with tempfile.TemporaryDirectory() as folder:
            book = peers.AddressBook(Path(folder) / "nodes.json", GENESIS)
            book.learn([("127.0.0.1", 1)], private=True)
            for _ in range(peers.FORGET_AFTER - 1):
                book.forget([("127.0.0.1", 1)])
            book.served(("127.0.0.1", 1))
            for _ in range(3 * peers.FORGET_AFTER):
                book.forget([("127.0.0.1", 1)])
            self.assertEqual(book.nodes(), [("127.0.0.1", 1)])


class ASilentNode(unittest.TestCase):

    def connection(self, answers_pings):
        """A node that opened its Work place, then never answers a question."""
        ours, theirs = socket.socketpair()
        self.addCleanup(theirs.close)
        link = peers.PeerConnection.__new__(peers.PeerConnection)
        link.host, link.port, link.magic, link.on_addresses = "127.0.0.1", 1, peers.TESTNET_MAGIC, None
        link._write, link._lock, link._calls = threading.Lock(), threading.Lock(), threading.Condition(threading.Lock())
        link._waiting, link._running, link._verack, link._heard = {}, 0, True, 0
        link.ready, link.closed, link.socket = threading.Event(), threading.Event(), ours
        threading.Thread(target=link._run, daemon=True).start()

        def node():
            data = b""
            try:
                while True:
                    part = theirs.recv(65536)
                    if not part:
                        return
                    data += part
                    while len(data) >= 24 and len(data) >= 24 + struct.unpack("<I", data[16:20])[0]:
                        size = struct.unpack("<I", data[16:20])[0]
                        command, payload, data = data[4:16].rstrip(b"\0"), data[24:24 + size], data[24 + size:]
                        if command == b"ping" and answers_pings:
                            theirs.sendall(peers.TESTNET_MAGIC + b"pong".ljust(12, b"\0") + struct.pack("<I", size)
                                           + peers._checksum(payload) + payload)
            except OSError:
                pass
        threading.Thread(target=node, daemon=True).start()
        self.addCleanup(link.close)
        return link

    def asked(self, answers_pings):
        link = self.connection(answers_pings)
        with patch.object(peers, "QUIET_ASK_SECONDS", .2), patch.object(peers, "DEAD_SECONDS", .3):
            began = time.monotonic()
            with self.assertRaises(peers.PeerError) as caught:
                link.ask("/v1/status", timeout=1.5)
        return link, caught.exception, time.monotonic() - began

    def test_a_dead_connection_is_left_in_seconds(self):
        link, error, seconds = self.asked(False)
        self.assertNotIsInstance(error, peers.PeerTimeout, "the same question goes to the spare node")
        self.assertTrue(link.closed.is_set())
        self.assertLess(seconds, 1.2)

    def test_a_slow_node_that_answers_a_ping_is_kept(self):
        link, error, _ = self.asked(True)
        self.assertIsInstance(error, peers.PeerTimeout)
        self.assertFalse(link.closed.is_set())


class OneDrawPerReport(yes.TheOwnerSaysYes):
    """Ticket 227: a report reached some nodes 1 s before a block and the others with it."""

    def test_both_audits_begin_on_one_draw(self):
        q, rid, before = self.reports[0]
        key, block = (q, rid), 96
        other = self.blocks.setdefault(block, m.vectors.beacon(77))
        for late in (0, 1):
            with self.subTest(late=late):
                self.begin(lambda *_: 0.05)
                rounds = [node.service.autonomous for node in self.nodes]
                for i, one in enumerate(rounds):  # two nodes hold the report on another block than the two others
                    with one.lock:
                        job, draw, height = one.prior[q]
                        beacon, at = (other, block) if i % 2 == late else (before, 97)
                        if job.draw.beacon != beacon:
                            self.assertEqual(one._anchor_verdict(job, beacon), at)
                            one.prior[q] = (*one._drawn_on(job, draw, beacon, at), at)
                self.assertEqual(len({one.prior[q][0].draw.beacon for one in rounds}), 2)
                for slot in (0, 1):
                    for one in rounds:
                        with one.lock:
                            one.offered.setdefault(ar.prior_key(q), set()).add((slot, f"0014{slot + 7:040x}"))
                    node = rounds[slot * 1 + late * 2 if slot * 1 + late * 2 < 4 else 3]
                    take = f"take{slot}{late}"
                    with node.lock:
                        node._hold(key, slot, f"0014{slot + 7:040x}", take, int(ar.time.time()),
                                   node.prior[q][0].draw.beacon)
                    owner = next(one for one in rounds if one._decides(one._owner_view(), key + (slot,)))
                    if owner is not node:
                        with owner.lock:
                            owner._hold(key, slot, f"0014{slot + 7:040x}", take, int(ar.time.time()),
                                        node.prior[q][0].draw.beacon)
                self.vc.run()
                self.assertEqual(len({one.prior[q][0].draw.beacon for one in rounds}), 1,
                                 "every node holds the report on one draw before any answer")
                granted = [one._granted(key, slot) for one in rounds for slot in (0, 1)]
                self.assertTrue(all(granted), "both places were given, and stay given")


def load_tests(loader, tests, pattern):
    suite = unittest.TestSuite()
    for case in (TheAddressBook, ASilentNode):
        suite.addTests(loader.loadTestsFromTestCase(case))
    suite.addTest(OneDrawPerReport("test_both_audits_begin_on_one_draw"))
    return suite


if __name__ == "__main__":
    unittest.main()
