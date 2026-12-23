"""Each audit take goes to the relay it was prepared for, even when two takes run at once.

The chosen relay used to sit in one attribute of the shared LightWorkClient
(_pending_audit_gateway), set and cleared by several threads: the ticket thread, the audit
prefetch and the reply sender. A take could then be sent to the relay another thread had
just chosen. Relays keep independent lease databases, so the allocation went to the wrong
pool. The relay now travels with the request.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_audit_gateway_routing.py
"""
import os
from pathlib import Path
import sys
import tempfile
from threading import Event, Lock, Thread, current_thread
from types import SimpleNamespace
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from compact_audit_worker import CompactAuditHandoff  # noqa: E402
import light_work_client as client_module  # noqa: E402

GENESIS = client_module.PRIVATE_FRESH_GOLD_GENESIS
HEAD, RELAY_HEAD = "a" * 64, "b" * 64
ACTOR = "5120" + "1" * 64


class Relays:
    """Two relays behind one shared client; records which relay received each take."""

    def __init__(self, folder):
        self.client = client_module.LightWorkClient("https://node0.example", GENESIS, "0" * 64,
                                                    fallbacks=(("https://node1.example", "1" * 64),))
        self.preferred = self.client.preferred_gateway
        self.other = next(gateway for gateway in self.client._gateways if gateway != self.preferred)
        for gateway in (self.preferred, self.other):
            self.client._audit_worker_leases[gateway] = True
            self.client._audit_paired_batches[gateway] = False
        self.client.status = self.status
        self.client._exchange_at = self.exchange
        self.takes, self.lock = [], Lock()
        self.hold = None
        cycle = SimpleNamespace(client=self.client, _report_state_lock=Lock(), script=ACTOR,
                                sign=lambda challenge: "signature", outbox=SimpleNamespace(root=Path(folder)),
                                _ready_head=lambda: HEAD)
        self.messages = []
        self.handoff = CompactAuditHandoff(cycle, None, None, self.messages.append)
        self.handoff._lease_worker = lambda: self.pause("lease") or "77" * 32

    def pause(self, where):
        if self.hold is not None:
            self.hold(where)

    def status(self, *, gateway=None, **ignored):
        return {"ready": True, "head_hash": HEAD if gateway in (None, self.preferred) else RELAY_HEAD}

    def exchange(self, endpoint, method, route, schema, payload):
        with self.lock:
            self.takes.append((current_thread().name, endpoint, payload["head_hash"]))
        self.pause("exchange")
        return {"ready": True, "head_hash": payload["head_hash"], "worker": payload["worker"],
                "assignments": [], "local": []}

    def first_take(self, name):
        return next((endpoint, head) for thread, endpoint, head in self.takes if thread == name)


class ConcurrentTakes(unittest.TestCase):
    def test_a_withdrawal_immediately_before_signing_prevents_the_take(self):
        with tempfile.TemporaryDirectory() as folder:
            relays = Relays(folder)
            handoff = relays.handoff
            handoff.request_lookup()
            relays.hold = lambda where: handoff.withdraw_lookup() if where == "lease" else None
            self.assertEqual(handoff.take_gold_batch(lambda: False, 2, None, expected_head=HEAD), ())
            self.assertFalse(relays.takes)

    def test_an_inflight_compact_take_is_not_lost_on_withdrawal(self):
        with tempfile.TemporaryDirectory() as folder:
            relays = Relays(folder)
            handoff = relays.handoff
            handoff.request_lookup()
            decisions = []
            def hold(where):
                if where == "exchange":
                    decisions.append(handoff.withdraw_lookup())
            relays.hold = hold
            self.assertEqual(handoff.take_gold_batch(lambda: False, 2, None, expected_head=HEAD), ())
            self.assertEqual(decisions, [False])
            self.assertTrue(handoff.withdraw_lookup(), "an empty reply must free the card")

    def test_two_concurrent_takes_reach_their_own_relays(self):
        with tempfile.TemporaryDirectory() as folder:
            relays = Relays(folder)
            a_paused, b_in_flight, a_sent = Event(), Event(), Event()

            def hold(where):
                name = current_thread().name
                if name == "A" and where == "lease" and not a_paused.is_set():
                    # A has chosen the preferred relay and is between its choice and its take.
                    a_paused.set()
                    b_in_flight.wait(5)
                elif name == "B" and where == "exchange" and not b_in_flight.is_set():
                    # B's take to the other relay is on the wire while A sends its own.
                    b_in_flight.set()
                    a_sent.wait(3)
                elif name == "A" and where == "exchange":
                    a_sent.set()

            relays.hold = hold
            results = {}

            def take(name):
                results[name] = relays.handoff.take_gold_batch(lambda: False, 1, None, expected_head=HEAD)

            first = Thread(target=take, args=("A",), name="A")
            first.start()  # turn 0: the preferred relay first
            self.assertTrue(a_paused.wait(5))
            second = Thread(target=take, args=("B",), name="B")
            second.start()  # turn 1: the other relay first
            first.join(10)
            second.join(10)
        self.assertEqual(results, {"A": (), "B": ()})
        self.assertEqual(relays.first_take("A"), (relays.preferred, HEAD), "A's take went to B's relay")
        self.assertEqual(relays.first_take("B"), (relays.other, RELAY_HEAD))
        self.assertEqual(relays.messages, [])
        self.assertFalse(hasattr(relays.client, "_pending_audit_gateway"))


class ExplicitRelay(unittest.TestCase):
    def test_take_target_and_head_follow_the_given_relay(self):
        with tempfile.TemporaryDirectory() as folder:
            relays = Relays(folder)
            client = relays.client
            self.assertEqual(client.compact_audit_take_target(), (relays.preferred, False))
            self.assertEqual(client.compact_audit_take_target(relays.other), (relays.other, False))
            self.assertEqual(client.compact_audit_retry_head(HEAD), HEAD)
            self.assertEqual(client.compact_audit_retry_head(HEAD, relays.preferred), HEAD)
            self.assertEqual(client.compact_audit_retry_head(HEAD, relays.other), RELAY_HEAD)
            payload = {"worker": "77" * 32, "actor": ACTOR, "limit": 1, "local": [], "signature": "s"}
            _, used = client.exchange_compact_audit(RELAY_HEAD, "take", payload, gateway=relays.other,
                                                    include_gateway=True)
            self.assertEqual(used, relays.other)
            _, used = client.exchange_compact_audit(HEAD, "take", payload, include_gateway=True)
            self.assertEqual(used, relays.preferred)
            self.assertEqual([endpoint for _, endpoint, _ in relays.takes], [relays.other, relays.preferred])


if __name__ == "__main__":
    unittest.main(verbosity=2)
