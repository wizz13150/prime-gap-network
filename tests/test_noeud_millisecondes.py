"""A full node keeps Core's head in memory (LightGateway.watch_head): its miners' questions no longer read Core each
time (Alex, 20 Dec 2026: "On devrait parler en millisecondes").

Course zero-doublon52 (WIZZ, 20 Dec 2026, 25 miners, load 35 on 8 cores): each node asked its Core for the head 2,500
to 4,000 times a minute, two reads per status question (getblockhash 0, getblockchaininfo), each in the queue of the
heavy Core calls; one head read waited up to 3.9 s, and the miner asking with it. Without the watching thread nothing
changes (every other test of the engine reads Core as before).

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_noeud_millisecondes.py
"""
import os
from pathlib import Path
import sys
import threading
import time
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from light_gateway import HeadChanged, LightGateway  # noqa: E402

GENESIS = "ab" * 32


def tip(height):
    return f"{height:064x}"


class Core:
    """getblockchaininfo, getblockhash 0 and waitfornewblock as Core answers them; every call is counted."""

    def __init__(self):
        self.calls, self.height, self.changed = [], 10, threading.Condition()

    def mine(self):
        with self.changed:
            self.height += 1
            self.changed.notify_all()

    def call(self, method, args=None):
        self.calls.append(method)
        if method == "getblockhash":
            return GENESIS
        if method == "getblockchaininfo":
            return {"bestblockhash": tip(self.height), "blocks": self.height, "headers": self.height,
                    "initialblockdownload": False}
        if method == "waitfornewblock":
            with self.changed:
                self.changed.wait_for(lambda: tip(self.height) != args[1], args[0] / 1000)
                return {"hash": tip(self.height), "height": self.height}
        raise AssertionError(method)


class WatchedHead(unittest.TestCase):
    def setUp(self):
        self.core = Core()
        self.gateway = LightGateway(self.core, GENESIS)
        self.stop = threading.Event()
        if not hasattr(self.gateway, "watch_head"):
            self.fail("This engine has no head watching thread: each question reads Core")
        self.watch = threading.Thread(target=self.gateway.watch_head, args=(self.stop,), daemon=True)
        self.watch.start()
        self.addCleanup(self.watch.join, 3)
        self.addCleanup(self.stop.set)
        deadline = time.monotonic() + 2
        while "waitfornewblock" not in self.core.calls and time.monotonic() < deadline:
            time.sleep(0.01)

    def test_a_hundred_status_questions_read_core_a_few_times(self):
        before = len(self.core.calls)
        for _ in range(100):
            self.assertEqual(self.gateway.status()["head_height"], 10)
        # The genesis once (first check), no head read but the watching thread's own (two calls a turn).
        self.assertLessEqual(len(self.core.calls) - before, 5)

    def test_a_new_block_is_seen_within_milliseconds(self):
        self.gateway.status()
        self.core.mine()
        began = time.monotonic()
        while self.gateway.status()["head_height"] != 11:
            self.assertLess(time.monotonic() - began, 0.3, "the new block was not seen")
            time.sleep(0.002)

    def test_a_request_on_an_old_head_is_refused(self):
        self.core.mine()
        time.sleep(0.1)
        self.assertEqual(self.gateway._ready_head(tip(11), "test")["head_height"], 11)
        with self.assertRaises(HeadChanged):
            self.gateway._ready_head(tip(10), "test")

    def test_a_new_block_wakes_the_audit_service_at_once(self):
        woken = threading.Event()
        self.gateway.__dict__.setdefault("tip_listeners", []).append(woken.set)
        self.core.mine()
        self.assertTrue(woken.wait(0.3), "the audit service slept its second")

    def test_a_silent_core_is_read_again_never_served_from_old_memory(self):
        self.stop.set()
        self.watch.join(3)
        self.core.height = 12  # the watching thread is gone: the next reading asks Core
        self.assertEqual(self.gateway.status()["head_height"], 12)


class WithoutWatching(unittest.TestCase):
    def test_each_status_reads_core_as_before(self):
        core = Core()
        gateway = LightGateway(core, GENESIS)
        gateway.status()
        gateway.status()
        self.assertEqual(core.calls, ["getblockhash", "getblockchaininfo"] * 2)


if __name__ == "__main__":
    unittest.main()
