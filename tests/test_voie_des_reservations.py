"""Bench zero-doublon42-w25 (WIZZ, 20 Dec 2026, 17:03): range 70 reached three nodes 9 to 11 s after the first one.

Its door drew it at 17:02:52.6 and published it at 17:02:58.5; node A had its announcement at 17:02:59.5 and judged it at
17:03:03.5. Both times the relay's single thread was inside one costly piece (a Core call of 3.8 s, a re-examination of
4.8 s): the fast lane ran between two costly pieces, never during one. They now have their own thread, the network one."""
import base64
import json
import threading
import time
import unittest

import test_neighbour_relay as tn
from work_relay import SCHEMA, piece_id


class Kind:
    def __init__(self, name, gate=None):
        self.name, self.gate, self.local = name, gate, []
        self.inside, self.delivered = threading.Event(), threading.Event()

    def verify(self, data):
        if self.gate is not None:
            self.inside.set()
            self.gate.wait(10)
        return True

    def deliver(self, data):
        self.delivered.set()

    def pieces(self):
        return list(self.local)


def inv(kind, data):
    h = piece_id(kind, data)
    return json.dumps(dict(v=SCHEMA, t="inv", h=h.hex(), s=[len(data)], u=[0],
                           p=[[0, kind, base64.b64encode(data).decode()]]))


class ControlPiecesHaveTheirOwnThread(unittest.TestCase):
    def setUp(self):
        self.core = tn.FakeCore(answer=False)
        self.core_call, self.core.call = self.core.call, self.call
        self.gate = threading.Event()
        self.driver = tn.NeighbourRelay(self.core, tn.ReplyRouter(self.core), lambda: None)
        self.slow = self.driver.add_kind(Kind("rosette", self.gate))
        self.reservation = self.driver.add_kind(Kind("reservation"))
        self.driver.start()
        self.addCleanup(self.driver.stop)
        self.addCleanup(self.gate.set)
        # The relay's thread enters one costly piece and stays in it.
        self.driver.offer(1, "a" * 32, inv("rosette", b"rosette" + b"r" * 80))
        self.assertTrue(self.slow.inside.wait(3), "the costly piece is being judged")

    def call(self, method, args):
        return [1, 2] if method == "getpgnworkpeers" else self.core_call(method, args)

    def announced(self, data):
        wanted = piece_id("reservation", data).hex()
        until = time.monotonic() + 2
        while time.monotonic() < until:
            peers = {peer for peer, _, reply, payload in list(self.core.sent)
                     if not reply and json.loads(payload).get("t") == "inv" and wanted in json.loads(payload)["h"]}
            if peers:
                return peers
            time.sleep(.01)
        return set()

    def test_a_neighbours_reservation_is_kept_and_passed_on_during_a_costly_piece(self):
        data = b"reservation-70" + b"s" * 80
        self.driver.offer(1, "b" * 32, inv("reservation", data))
        self.assertTrue(self.reservation.delivered.wait(2), "kept while the costly piece is still judged")
        self.assertEqual(self.announced(data), {2}, "and passed on to the other neighbour")
        self.assertFalse(self.gate.is_set())

    def test_this_nodes_own_reservation_leaves_during_a_costly_piece(self):
        data = b"reservation-71" + b"s" * 80
        self.reservation.local.append(data)
        self.driver.publish_soon()
        self.assertEqual(self.announced(data), {1, 2})

    def test_a_costly_piece_stays_on_the_relays_thread(self):
        names = []
        self.slow.verify = lambda data: names.append(threading.current_thread().name) or True
        self.driver.offer(1, "c" * 32, inv("rosette", b"rosette-2" + b"r" * 80))
        time.sleep(.6)
        self.assertEqual(names, [], "never judged by the network thread")
        self.gate.set()
        until = time.monotonic() + 3
        while not names and time.monotonic() < until:
            time.sleep(.01)
        self.assertEqual(names, ["gold-neighbour-relay"])

    def test_a_reservation_waiting_for_its_owners_lease_end_is_kept_once_it_comes(self):
        """The owner's next reservation waits for the end of its lease: judged again by the network thread too."""
        ended = threading.Event()
        end = self.driver.add_kind(Kind("reservation-end"))
        end.deliver = lambda data: ended.set()
        end.wake_keys = lambda data: ((), {("owner", "E05")})
        self.reservation.verify = lambda data: True if ended.is_set() else None
        self.reservation.wake_keys = lambda data: ({("owner", "E05")}, ())
        self.driver.offer(1, "d" * 32, inv("reservation", b"reservation-72" + b"s" * 80))
        time.sleep(.1)
        self.assertFalse(self.reservation.delivered.is_set())
        began = time.monotonic()
        self.driver.offer(1, "e" * 32, inv("reservation-end", b"end-of-71" + b"e" * 80))
        self.assertTrue(self.reservation.delivered.wait(3), "kept while the costly piece is still judged")
        self.assertLess(time.monotonic() - began, .7, "woken by the end, not by its timer")


if __name__ == "__main__":
    unittest.main()
