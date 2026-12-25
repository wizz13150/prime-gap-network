"""The end of a lease always leaves, before the card's next ticket (bench 53, 21 Dec 2026, stopped at 01:47).

E02's card 0 finished ticket 22 (range 21) at 01:46:27. The reply to its report deposit was cut: door A had staged the
report, the miner never knew it, and the end of the lease (the light piece that frees the card everywhere within a
second) was only sent after a confirmed deposit, so it never left. At 01:47:08 the card reserved range 110. Nodes A and
C held the report and took it in 2 s; nodes B and D did not, still saw the card on range 21, and held range 110 for
more than 21 s (judged "later" seven times until 01:48:10). The bench's guard stopped it.

Release before acquire, acknowledged (the client order of Chubby or etcd sessions, Raft's client sequence numbers):
  1. the end leaves even when the deposit's answer is lost;
  2. "no-report" (the door has not the report yet) is tried again, as "unknown" was;
  3. a card's next reservation waits for the end of its previous lease (a few seconds at most).
The nodes already wake a waiting reservation the moment its owner's end arrives (wake keys "owner").
"""

from pathlib import Path
import sys
import threading
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_fin_de_bail as base  # noqa: E402
from test_fin_de_bail import HOUR, OWNER_ONE, _door_client, _report, piece  # noqa: E402

HEAD = "d5" * 32


class EndAlwaysLeaves(unittest.TestCase):
    def setUp(self):
        import light_work_client as lwc
        self.lwc = lwc
        self.lease = piece(OWNER_ONE, 1000, int(time.time()) + HOUR)
        self.client = _door_client(lwc)

    def test_no_report_is_tried_again_until_kept(self):
        answers = [{"end": {"kept": False, "refusal": "no-report"}}, {"end": {"kept": False, "refusal": "no-report"}},
                   {"end": {"kept": True}}]
        calls = []
        self.client._exchange_at = lambda *args: calls.append(1) or answers.pop(0)
        self.client._door_end(_report(self.lease), HEAD, "door").join(10)
        self.assertEqual((len(calls), answers), (3, []))

    def test_a_forged_or_stale_refusal_is_not_tried_again(self):
        calls = []
        self.client._exchange_at = lambda *args: calls.append(1) or {"end": {"kept": False, "refusal": "False"}}
        self.client._door_end(_report(self.lease), HEAD, "door").join(10)
        self.assertEqual(len(calls), 1)

    def test_the_end_leaves_when_the_deposit_answer_is_cut(self):
        sent = []

        def at(gateway, method, route, schema, payload):
            sent.append(route)
            if route == "/v1/planned-report":
                raise self.lwc.WorkConnectionError("The connection was cut")
            return {"end": {"kept": True}}
        self.client._exchange_at = at
        self.client._assigned_work_gateway = lambda head, report: "door"
        self.client._door_tickets = object()
        with self.assertRaises(self.lwc.WorkConnectionError):
            self.client.stage_compact_report(base.CHAIN, HEAD, _report(self.lease), "c2lnbmF0dXJl")
        for _ in range(100):
            if "/v1/self-reservation-end" in sent:
                break
            time.sleep(0.05)
        self.assertEqual(sent, ["/v1/planned-report", "/v1/self-reservation-end"])

    def test_two_ends_do_not_rush_the_same_door(self):
        other = piece(OWNER_ONE, 1001, self.lease.deadline)
        reached, release = threading.Event(), threading.Event()
        calls = []
        self.client._gateways = ("door", "spare")

        def at(gateway, method, route, schema, payload):
            calls.append(gateway)
            if gateway == "door":
                reached.set()
                release.wait(5)
            return {"end": {"kept": True}}

        self.client._exchange_at = at
        first = self.client._door_end(_report(self.lease), HEAD, "door")
        try:
            self.assertTrue(reached.wait(2))
            second = self.client._door_end(_report(other), HEAD, "door")
            second.join(2)
            self.assertFalse(second.is_alive())
            self.assertEqual(calls, ["door", "spare"])
        finally:
            release.set()
            first.join(2)


class NextTicketAfterTheEnd(unittest.TestCase):
    class Stop(Exception):
        pass

    def offer_started(self, client, worker=0):
        """When _door_offer starts its real work (the exclusions of the next draw)."""
        started = []

        def exclusions(now):
            started.append(time.monotonic())
            raise self.Stop()
        tickets = type("T", (), {"worker": worker, "exclusions": staticmethod(exclusions)})()
        begun = time.monotonic()
        with self.assertRaises(self.Stop):
            client._door_offer(tickets, HEAD, base.CHAIN, OWNER_ONE, None, int(time.time()))
        return started[0] - begun

    def test_the_next_reservation_waits_for_the_previous_end(self):
        import light_work_client as lwc
        client = _door_client(lwc)
        fence = threading.Event()
        client._end_fences = {0: fence}
        threading.Timer(0.3, fence.set).start()
        waited = self.offer_started(client)
        self.assertGreater(waited, 0.25)
        self.assertLess(waited, 1.0)  # at once after the end, never the whole bound

    def test_no_pending_end_no_wait(self):
        import light_work_client as lwc
        client = _door_client(lwc)
        self.assertLess(self.offer_started(client), 0.05)
        client._end_fences = {1: threading.Event()}  # another card's end never holds this one
        self.assertLess(self.offer_started(client, worker=0), 0.05)

    def test_the_wait_is_bounded(self):
        import light_work_client as lwc
        client = _door_client(lwc)
        client.END_FENCE_SECONDS = 0.2
        client._end_fences = {0: threading.Event()}  # a door that never answers: the card goes on
        waited = self.offer_started(client)
        self.assertGreater(waited, 0.15)
        self.assertLess(waited, 0.6)

    def test_the_end_thread_opens_the_fence_whatever_happens(self):
        import light_work_client as lwc
        client = _door_client(lwc)
        lease = piece(OWNER_ONE, 1000, int(time.time()) + HOUR)
        client._exchange_at = lambda *args: (_ for _ in ()).throw(lwc.WorkConnectionError("down"))
        client._door_end(_report(lease), HEAD, "door").join(10)
        self.assertTrue(client._end_fences[lease.worker].is_set())


if __name__ == "__main__":
    unittest.main()
