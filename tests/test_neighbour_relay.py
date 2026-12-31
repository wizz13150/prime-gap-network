"""Plan 81, section 16: the neighbour relay wired into the engine, for tickets.

1. One reply router: call_work_peer and the relay never take each other's replies,
   timeouts are those of today, an unclaimed reply is counted then dropped, and
   without a router call_work_peer polls its own reply as before.
2. One offer reader: _poll_native_work answers a relay frame at once, without a
   gateway slot or the executor; any other frame takes the current path.
3. The relay keeps at most 2 of the Core's 4 exchanges per neighbour.
4. Ticket verdicts: True, False, None (not yet) and STALE (hour over, no strike),
   and a ticket travels from one node's frontier to its neighbour's.
"""
from collections import deque
from dataclasses import asdict
import json
from pathlib import Path
from struct import pack
import sys
import threading
import time
import unittest
import unittest.mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
import native_work_transport as transport
from native_work_transport import ReplyRouter, active_router, call_work_peer
import neighbour_relay
from neighbour_relay import NeighbourRelay, decode_ticket, encode_ticket, judge_ticket
from active_frontier import Grant, Scope
import work_relay
from work_relay import STALE, WorkRelay, is_relay_frame

GENESIS = "7f" * 32
EPOCH = "5e" * 32
HEAD = "a1" * 32
OTHER_HEAD = "b2" * 32
ISSUER = "0014" + "11" * 20
OWNER = "0014" + "22" * 20
NOW = 50_000          # median time of this node's head
ISSUED = 49_000       # median time of the grant's head
DEADLINE = ISSUED + 3600


class MethodMissing(Exception):
    code = -32601


class FakeCore:
    """The Core's Work reply queue, as seen through RPC: one queue for the whole node."""

    def __init__(self, *, answer=True, accept=True):
        self.answer, self.accept = answer, accept
        self.replies = deque()
        self.cond = threading.Condition()
        self.sent = []
        self.unfiltered_polls = 0
        self.missing = False

    def reply(self, peer, identity, payload):
        with self.cond:
            self.replies.append({"peer": peer, "id": identity, "payload": payload})
            self.cond.notify_all()

    def call(self, method, args):
        if self.missing:
            raise MethodMissing("Method not found")
        if method == "pgnworksend":
            peer, identity, reply, payload = args
            self.sent.append((peer, identity, reply, payload))
            if not self.accept:
                return False
            if self.answer and not reply:
                frame = json.loads(payload)
                body = json.dumps({"id": identity, "status": 200, "payload": {"route": frame["route"], "peer": peer}})
                # Answered later, in the reverse order of the requests.
                delay = 0.15 if peer == 1 else 0.05
                threading.Timer(delay, self.reply, (peer, identity, body)).start()
            return True
        if method == "pgnworkpoll":
            assert args[0] is True and 1 <= args[1] <= 250
            wanted = tuple(args[2:4]) if len(args) == 4 else None
            if wanted is None:
                self.unfiltered_polls += 1
            until = time.monotonic() + args[1] / 1000
            with self.cond:
                while True:
                    for message in list(self.replies):
                        if wanted is None or (message["peer"], message["id"]) == wanted:
                            self.replies.remove(message)
                            return message
                    remaining = until - time.monotonic()
                    if remaining <= 0:
                        return None
                    self.cond.wait(remaining)
        raise AssertionError(method)


class RouterTest(unittest.TestCase):
    def setUp(self):
        self.assertIsNone(active_router())

    def tearDown(self):
        router = active_router()
        if router is not None:
            router.stop()

    def test_without_router_call_work_peer_polls_its_own_reply(self):
        core = FakeCore()
        status, payload = call_work_peer(core, 1, "/v1/status", {}, timeout=1.0)
        self.assertEqual((status, payload), (200, {"route": "/v1/status", "peer": 1}))
        self.assertEqual(core.unfiltered_polls, 0)

    def test_no_stolen_replies_between_engine_calls_and_relay_exchanges(self):
        core = FakeCore()
        router = ReplyRouter(core)
        router.start()
        self.assertIs(active_router(), router)
        relay_replies = []
        router.expect(1, "c" * 32, relay_replies.append)
        results = {}

        def call(peer, route):
            results[peer] = call_work_peer(core, peer, route, {}, timeout=1.5)

        threads = [threading.Thread(target=call, args=(peer, route))
                   for peer, route in ((1, "/v1/status"), (2, "/v1/work-active-grants"))]
        for thread in threads:
            thread.start()
        core.reply(1, "c" * 32, '{"v":"pgnrelay1","t":"ack"}')   # the relay's own reply
        core.reply(3, "d" * 32, "nobody waits for this")         # a stranger's late reply
        for thread in threads:
            thread.join(3)
        self.assertEqual(results[1], (200, {"route": "/v1/status", "peer": 1}))
        self.assertEqual(results[2], (200, {"route": "/v1/work-active-grants", "peer": 2}))
        deadline = time.monotonic() + 2
        while router.stats["unclaimed"] < 1 and time.monotonic() < deadline:
            time.sleep(.01)
        self.assertEqual([m["id"] for m in relay_replies], ["c" * 32])
        self.assertEqual(router.stats["delivered"], 3)
        self.assertEqual(router.stats["unclaimed"], 1)
        self.assertEqual(router.pending(), 0)
        router.stop()
        self.assertIsNone(active_router())

    def test_timeout_is_unchanged_and_a_late_reply_is_dropped(self):
        core = FakeCore(answer=False)
        for routed in (False, True):
            router = ReplyRouter(core) if routed else None
            if router is not None:
                router.start()
            started = time.monotonic()
            with self.assertRaises(TimeoutError):
                call_work_peer(core, 4, "/v1/status", {}, timeout=0.4, identity="e" * 32)
            elapsed = time.monotonic() - started
            self.assertGreaterEqual(elapsed, 0.39)
            self.assertLess(elapsed, 0.9)
            if router is not None:
                self.assertEqual(router.pending(), 0)
                core.reply(4, "e" * 32, "{}")
                deadline = time.monotonic() + 2
                while router.stats["unclaimed"] < 1 and time.monotonic() < deadline:
                    time.sleep(.01)
                self.assertEqual(router.stats["unclaimed"], 1)
                router.stop()

    def test_refused_send_forgets_the_registration(self):
        core = FakeCore(accept=False)
        router = ReplyRouter(core)
        router.start()
        with self.assertRaises(TimeoutError):
            call_work_peer(core, 1, "/v1/status", {}, timeout=1.0)
        self.assertEqual(router.pending(), 0)
        router.stop()

    def test_registrations_expire(self):
        clock = [100.0]
        router = ReplyRouter(FakeCore(), clock=lambda: clock[0])
        router.expect(1, "a" * 32, lambda message: None, lifetime=15)
        router.sweep()
        self.assertEqual(router.pending(), 1)
        clock[0] += 15
        router.sweep()
        self.assertEqual((router.pending(), router.stats["expired"]), (0, 1))
        self.assertFalse(router.route({"peer": 1, "id": "a" * 32, "payload": "{}"}))
        self.assertEqual(router.stats["unclaimed"], 1)
        self.assertFalse(router.route({"peer": "x", "id": 5}))
        self.assertEqual(router.stats["bad_reply"], 1)

    def test_core_without_work_api_stops_the_router_and_calls_fall_back(self):
        core = FakeCore()
        core.missing = True
        router = ReplyRouter(core)
        router.start()
        router._thread.join(2)
        self.assertIsNone(active_router())
        core.missing = False
        self.assertEqual(call_work_peer(core, 2, "/v1/status", {})[0], 200)
        self.assertEqual(core.unfiltered_polls, 0)


class ReaderDispatchTest(unittest.TestCase):
    """_poll_native_work stays the only offer reader and answers relay frames itself."""

    def run_reader(self, frames, relay):
        import gold_gateway_server as module
        from threading import BoundedSemaphore, Event
        stop = Event()
        sent, submitted = [], []

        class Rpc:
            def call(self, method, args):
                if method == "pgnworkpoll":
                    assert args == [False, 250]
                    if frames:
                        return frames.pop(0)
                    stop.set()
                    return None
                if method == "pgnworksend":
                    sent.append(args)
                    return True
                raise AssertionError(method)

        class Executor:
            def submit(self, function, *args):
                submitted.append(args[1:])

        class Signer:
            rpc = Rpc()

        class Gateway:
            work_signer = Signer()

        server = object.__new__(module.GoldGatewayServer)
        server.gateway, server.executor, server.relay = Gateway(), Executor(), relay
        server.slots = BoundedSemaphore(4)
        server._poll_native_work(stop)
        free = 0
        while server.slots.acquire(blocking=False):
            free += 1
        return sent, submitted, free

    def test_relay_frame_is_answered_in_the_reader_without_a_slot(self):
        class Relay:
            offers = []

            def offer(self, peer, identity, payload):
                self.offers.append((peer, identity, payload))
                return '{"v":"pgnrelay1","t":"ack"}'

        inv = '{"v":"pgnrelay1","t":"inv","h":"%s","s":[10]}' % ("ab" * 32)
        work = json.dumps({"id": "2" * 32, "route": "/v1/status", "payload": {}})
        relay = Relay()
        sent, submitted, free = self.run_reader(
            [{"peer": 3, "id": "1" * 32, "payload": inv}, {"peer": 3, "id": "2" * 32, "payload": work},
             {"peer": 3, "id": "bad", "payload": inv}], relay)
        self.assertTrue(is_relay_frame(inv))
        self.assertEqual(relay.offers, [(3, "1" * 32, inv)])
        self.assertEqual(sent, [[3, "1" * 32, True, '{"v":"pgnrelay1","t":"ack"}']])
        self.assertEqual(submitted, [(3, "2" * 32, work)])
        self.assertEqual(free, 3)  # the executor stub never releases the work frame's slot

    def test_without_relay_every_frame_takes_the_current_path(self):
        inv = '{"v":"pgnrelay1","t":"inv","h":"%s","s":[10]}' % ("ab" * 32)
        sent, submitted, free = self.run_reader([{"peer": 3, "id": "1" * 32, "payload": inv}], None)
        self.assertEqual((sent, submitted, free), ([], [(3, "1" * 32, inv)], 3))

    def test_failed_relay_offer_is_still_answered(self):
        class Relay:
            def offer(self, peer, identity, payload):
                raise RuntimeError("relay broke")

        inv = '{"v":"pgnrelay1","t":"inv","h":"%s","s":[10]}' % ("ab" * 32)
        with self.assertLogs("gold_gateway_server", "ERROR"):
            sent, submitted, free = self.run_reader([{"peer": 3, "id": "1" * 32, "payload": inv}], Relay())
        self.assertEqual(submitted, [])
        self.assertEqual(free, 4)
        self.assertEqual(len(sent), 1)
        self.assertEqual(sent[0][:3], [3, "1" * 32, True])
        self.assertEqual(json.loads(sent[0][3])["payload"]["error"], "invalid_work_frame")


class RefusedOfferAnswerTest(unittest.TestCase):
    """A refused offer is answered at once: Core would keep it in an exchange slot for 15 s (audit B1)."""

    def serve(self, payload, gateway=None):
        import gold_gateway_server as module
        from threading import BoundedSemaphore
        sent = []

        class Rpc:
            def call(self, method, args):
                if method == "pgnworksend":
                    sent.append(args)
                    return True
                if method == "getpeerinfo":
                    return []
                raise AssertionError(method)

        class Gateway:
            def status(self):
                return {"ok": True}

        server = object.__new__(module.GoldGatewayServer)
        server.gateway = gateway or Gateway()
        server.slots = BoundedSemaphore(1)
        self.assertTrue(server.slots.acquire(blocking=False))
        server._serve_native_work(Rpc(), 5, "7" * 32, payload)
        self.assertTrue(server.slots.acquire(blocking=False), "the slot must be released")
        self.assertEqual(len(sent), 1)
        self.assertEqual(sent[0][:3], [5, "7" * 32, True])
        return json.loads(sent[0][3])

    def test_malformed_frames_get_an_error_reply(self):
        for payload in ("not json", "[]", json.dumps({"id": "7" * 32, "route": "/v1/status"}),
                        json.dumps({"id": "8" * 32, "route": "/v1/status", "payload": {}}),
                        '{"id":"%s","id":"%s","route":"/v1/status","payload":{}}' % ("7" * 32, "7" * 32)):
            with self.subTest(payload=payload):
                reply = self.serve(payload)
                self.assertEqual(reply["id"], "7" * 32)
                self.assertEqual(reply["status"], 400)
                self.assertEqual(reply["payload"], {"schema": "PGN_LIGHT_ERROR_V1", "error": "invalid_work_frame"})

    def test_text_that_cannot_be_encoded_gets_an_error_reply(self):
        with self.assertLogs("gold_gateway_server", "ERROR"):
            reply = self.serve('{"id":"\ud800"}')
        self.assertEqual(reply["payload"]["error"], "invalid_work_frame")

    def test_a_valid_frame_still_gets_its_answer(self):
        reply = self.serve(json.dumps({"id": "7" * 32, "route": "/v1/status", "payload": {}}))
        self.assertEqual(reply["id"], "7" * 32)
        self.assertNotEqual(reply["payload"].get("error"), "invalid_work_frame")


class SlotShareTest(unittest.TestCase):
    def test_relay_keeps_at_most_two_exchanges_per_neighbour(self):
        class Transport:
            sends = []

            def peers(self):
                return [5]

            def send(self, peer, xid, reply, payload):
                self.sends.append((peer, reply))
                return True

            def poll(self, *args):
                return None

        relay = WorkRelay(Transport(), lambda kind, data: True, max_per_peer=2)
        relay.refresh_peers()
        for index in range(2 * work_relay.INV_MAX + 10):
            relay.publish("ticket", b"t%d" % index, flush=False)
        relay.flush()
        relay.flush(now=time.monotonic() + 1)
        self.assertEqual(relay.snapshot()["outstanding"], 2)
        self.assertEqual(len(Transport.sends), 2)
        self.assertEqual(WorkRelay(Transport(), None).max_per_peer, work_relay.MAX_PER_PEER)
        for bad in (0, 5, "2"):
            with self.assertRaises(ValueError):
                WorkRelay(Transport(), None, max_per_peer=bad)


class SilentTransport:
    """Accepts every offer and never answers, like a neighbour running an engine without the relay."""

    def __init__(self, peers):
        self.ids, self.sends = list(peers), []

    def peers(self):
        return self.ids

    def send(self, peer, xid, reply, payload):
        self.sends.append((peer, xid))
        return True

    def poll(self, *args):
        return None


def in_flight(relay):
    return sum(len(state.outstanding) for state in relay._peers.values())


class SilentNeighbourTest(unittest.TestCase):
    def test_silent_neighbour_is_backed_off_then_forgiven(self):
        clock = [1000.0]
        transport = SilentTransport([5])
        relay = WorkRelay(transport, lambda kind, data: True, clock=lambda: clock[0], max_per_peer=2)
        relay.refresh_peers()
        relay._next_refresh = float("inf")  # the peer list stays as set
        for index in range(2 * work_relay.INV_MAX + 10):
            relay.publish("ticket", b"s%d" % index, flush=False)

        def at(when):
            clock[0] = when
            relay._expire(when)
            relay.flush(when)
            relay.flush(when)
            return len(transport.sends)

        self.assertEqual(at(1000.0), 2)        # two offers: the normal share
        self.assertEqual(at(1015.0), 2)        # both unanswered: backed off 15 s
        self.assertEqual(at(1029.9), 2)
        start, delays = 1030.0, []
        for _ in range(9):
            sends = at(start)
            self.assertEqual(sends - len(delays) - 2, 1)  # one probe, never more
            self.assertEqual(in_flight(relay), 1)
            expiry = start + work_relay.EXCHANGE_LIFETIME
            relay._expire(expiry)
            delay = relay._peers[5].quiet_until - expiry
            delays.append(delay)
            self.assertEqual(at(expiry + delay - 0.1), sends)  # nothing while backing off
            start = expiry + delay
        self.assertEqual(delays, [30.0, 60.0, 120.0, 240.0, 480.0, 600.0, 600.0, 600.0, 600.0])
        at(start)
        probe = transport.sends[-1][1]
        self.assertTrue(relay.handle_reply(5, probe, '{"v":"pgnrelay1","t":"ack"}'))
        before = len(transport.sends)
        self.assertEqual(at(start + 1) - before, 2)  # it answered: two slots again, no wait
        self.assertEqual((relay._peers[5].silent, relay._peers[5].quiet_until), (0, 0.0))

    def test_a_single_unanswered_offer_does_not_back_off(self):
        clock = [1000.0]
        transport = SilentTransport([5])
        relay = WorkRelay(transport, lambda kind, data: True, clock=lambda: clock[0], max_per_peer=2)
        relay.refresh_peers()
        relay._next_refresh = float("inf")
        relay.publish("ticket", b"one", flush=False)
        relay.flush(1000.0)
        relay._expire(1015.0)
        relay.flush(1015.0)
        self.assertEqual(len(transport.sends), 2)  # resent at once
        self.assertEqual(relay._peers[5].silent, 1)


class GlobalCapTest(unittest.TestCase):
    def test_relay_never_holds_more_than_its_total_share(self):
        transport = SilentTransport(range(20))
        relay = WorkRelay(transport, lambda kind, data: True, max_per_peer=2, max_in_flight=16)
        relay.refresh_peers()
        for index in range(2 * work_relay.INV_MAX + 10):
            relay.publish("ticket", b"g%d" % index, flush=False)
        for _ in range(3):
            relay.flush()
        self.assertEqual((in_flight(relay), len(transport.sends)), (16, 16))
        self.assertLessEqual(max(len(s.outstanding) for s in relay._peers.values()), 2)
        self.assertEqual(WorkRelay(transport, None).max_in_flight, work_relay.MAX_IN_FLIGHT)
        for bad in (0, 33, 1.5):
            with self.assertRaises(ValueError):
                WorkRelay(transport, None, max_in_flight=bad)

    def test_the_publish_sweep_leaves_before_maintenance(self):
        """WIZZ zero-doublon18 (20 Dec 2026): a node's own reservation, published by the sweep, waited about 4 s for
        the flush that came after maintenance (the judgements and deliveries of what neighbours sent)."""
        driver = NeighbourRelay(FakeCore(), ReplyRouter(FakeCore()), lambda: None)
        calls = []
        driver.relay.maintain = lambda *a, **k: calls.append("maintain")
        driver.relay.flush = lambda *a, **k: calls.append("flush")
        driver._next_publish = 0.0
        driver.work_turn(0)
        self.assertEqual(calls[:2], ["flush", "maintain"])

    def test_engine_relay_takes_half_of_the_core_slots_and_is_off_by_default(self):
        engine = NeighbourRelay(FakeCore(), ReplyRouter(FakeCore()), lambda: None).relay
        self.assertEqual((engine.max_per_peer, engine.max_in_flight), (2, 16))
        import gold_gateway_server as module
        self.assertIs(module.GoldGatewayServer.neighbour_relay, False)


def make_grant(*, ordinal=4, mtp=ISSUED, deadline=DEADLINE, head=HEAD, epoch=EPOCH, issuer=ISSUER):
    proof = pack("<Q", deadline) + b"\x01" * 24 + bytes.fromhex(epoch)[::-1] + pack("<Q", ordinal)
    return Grant(head, mtp, ordinal, 1_000 + ordinal, OWNER, issuer, proof.hex(), "ee" * 70)


class HearFirstTest(unittest.TestCase):
    """The first ticket after an opening waits for the neighbours' reservations, and for them only."""

    def relay(self, opened):
        relay = NeighbourRelay(FakeCore(), None, lambda: None, opened_at=lambda: self.opened)
        self.opened, self.heard, self.notes = opened, False, []
        relay.relay.heard = lambda: self.heard
        relay.relay.control_turn = lambda: self.notes.append(relay.relay.only_notes)
        relay._threads = [None]
        return relay

    def waits(self, relay):
        """Whether a ticket asked now would wait."""
        with unittest.mock.patch.object(neighbour_relay, "HEAR_SECONDS", 0.0):
            before = relay._heard
            relay.hear_first()
        return before is None or before != self.opened

    def test_it_notes_until_it_opens_then_listens(self):
        relay = self.relay(None)
        relay.network_turn(0)
        self.assertEqual(self.notes, [True])
        judged = []
        relay.relay.judge_again = lambda: judged.append(len(self.notes))
        self.opened = 100.0
        relay.network_turn(0)
        relay.network_turn(0)
        self.assertEqual((self.notes, judged), ([True, False, False], [1]))  # once, before that very turn
        self.assertTrue(self.waits(relay))
        waiting = threading.Thread(target=relay.hear_first)
        waiting.start()
        waiting.join(0.05)
        self.assertTrue(waiting.is_alive())
        self.heard = True
        relay.network_turn(0)
        waiting.join(2)
        self.assertFalse(waiting.is_alive())
        self.assertFalse(self.waits(relay))

    def test_it_listens_again_after_each_opening_even_one_no_turn_saw_closed(self):
        relay = self.relay(100.0)
        self.heard = True
        relay.network_turn(0)
        self.assertFalse(self.waits(relay))
        forgotten = []
        relay.relay.forget_heard = lambda: forgotten.append(1)
        self.opened, self.heard = 200.0, False
        self.assertTrue(self.waits(relay))      # at once, before the relay's next turn
        relay.network_turn(0)
        self.assertEqual((forgotten, self.waits(relay)), ([1], True))

    def test_neighbours_that_never_answer_hold_the_ticket_a_few_seconds_only(self):
        relay = self.relay(100.0)
        relay.network_turn(0)
        self.assertTrue(self.waits(relay))
        relay._opened_turn -= neighbour_relay.HEAR_SECONDS
        relay.relay.control_turn = lambda: 1 / 0  # not even when every turn fails
        with self.assertRaises(ZeroDivisionError):
            relay.network_turn(0)
        self.assertFalse(self.waits(relay))


class Frontier:
    def __init__(self, grants=()):
        self.grants = list(grants)
        self.signature_ok, self.native_ok, self.branch = True, True, {HEAD: ISSUED}
        self.received = []

    def owns(self, issuer, ordinal):
        return issuer == ISSUER and ordinal % 2 == 0

    def verify_signature(self, issuer, challenge, signature):
        return self.signature_ok

    def branch_mtp(self, scope, head):
        return self.branch.get(head)

    def verify_native(self, scope, grant):
        return self.native_ok

    def observed(self, scope):
        return list(self.grants)


class Active:
    def __init__(self, grants=()):
        self.scope = Scope(GENESIS, EPOCH, HEAD, NOW)
        self.frontier = Frontier(grants)

    def receive(self, payload):
        self.frontier.received.append(payload)
        return {"head": HEAD, "received": len(payload["grants"])}


class TicketVerdictTest(unittest.TestCase):
    def verdict(self, active=None, grant=None, data=None):
        active = active or Active()
        return judge_ticket(active, data if data is not None else encode_ticket(active.scope, grant or make_grant()))

    def test_encoding_is_canonical(self):
        scope = Active().scope
        data = encode_ticket(scope, make_grant())
        self.assertEqual(decode_ticket(data), (GENESIS, EPOCH, make_grant()))
        spaced = json.dumps(json.loads(data)).encode()
        with self.assertRaises(ValueError):
            decode_ticket(spaced)

    def test_valid_ticket(self):
        self.assertIs(self.verdict(), True)

    def test_false_verdicts(self):
        scope = Active().scope
        cases = {
            "malformed": b"not json",
            "not canonical": json.dumps(json.loads(encode_ticket(scope, make_grant()))).encode(),
            "other chain": encode_ticket(Scope("6f" * 32, EPOCH, HEAD, NOW), make_grant()),
            "not owned": encode_ticket(scope, make_grant(ordinal=5)),
            "foreign issuer": encode_ticket(scope, make_grant(issuer="0014" + "33" * 20)),
        }
        for name, data in cases.items():
            with self.subTest(name):
                self.assertIs(self.verdict(data=data), False)
        bad = make_grant()
        tampered = json.loads(encode_ticket(scope, bad))
        tampered["grant"]["proof"] = bad.proof[:-80] + "00" * 32 + bad.proof[-16:]
        data = json.dumps(tampered, sort_keys=True, separators=(",", ":")).encode()
        self.assertIs(self.verdict(data=data), False)  # proof bound to another epoch
        for attribute in ("signature_ok", "native_ok"):
            active = Active()
            setattr(active.frontier, attribute, False)
            self.assertIs(self.verdict(active), False, attribute)
        active = Active()
        active.frontier.branch[HEAD] = ISSUED + 1  # lies about its issuance time
        self.assertIs(self.verdict(active), False)

    def test_stale_ticket_is_refused_without_strike(self):
        self.assertEqual(self.verdict(grant=make_grant(deadline=NOW)), STALE)
        active = Active()
        active.frontier.signature_ok = False
        self.assertIs(self.verdict(active, grant=make_grant(deadline=NOW)), False)  # a forgery is never stale

    def test_not_yet(self):
        self.assertIsNone(self.verdict(grant=make_grant(head=OTHER_HEAD)))   # block not received
        self.assertIsNone(self.verdict(grant=make_grant(mtp=NOW + 1, deadline=NOW + 3600)))  # after our head
        other = Active()
        other.scope = Scope(GENESIS, "4d" * 32, HEAD, NOW)
        self.assertIsNone(judge_ticket(Active(), encode_ticket(other.scope, make_grant(epoch="4d" * 32))))

    def test_relay_verify_wrapper(self):
        active = Active()
        relay = NeighbourRelay(FakeCore(), ReplyRouter(FakeCore()), lambda: active)
        data = encode_ticket(active.scope, make_grant())
        self.assertIs(relay.verify("ticket", data), True)
        self.assertEqual(relay.verify("report", b"x"), STALE)  # not carried yet: no strike
        self.assertIsNone(NeighbourRelay(FakeCore(), ReplyRouter(FakeCore()), lambda: None).verify("ticket", data))

        def broken():
            raise RuntimeError("Core unavailable")
        self.assertIsNone(NeighbourRelay(FakeCore(), ReplyRouter(FakeCore()), broken).verify("ticket", data))

    def test_received_ticket_goes_to_the_frontier(self):
        active = Active()
        relay = NeighbourRelay(FakeCore(), ReplyRouter(FakeCore()), lambda: active)
        relay.on_piece("00", "ticket", encode_ticket(active.scope, make_grant()))
        self.assertEqual(active.frontier.received, [{"scope": asdict(active.scope), "grants": [asdict(make_grant())]}])
        self.assertEqual(relay.stats["tickets_in"], 1)


class EchoKind:
    """A carried kind for the registry tests: holds pieces, accepts those starting with b"ok"."""

    def __init__(self, name="report"):
        self.name, self.held, self.delivered = name, [], []

    def verify(self, data):
        if data.startswith(b"boom"):
            raise RuntimeError("check failed")
        return data.startswith(b"ok")

    def deliver(self, data):
        if data.startswith(b"okbad"):
            raise ValueError("refused at delivery")
        self.delivered.append(data)

    def pieces(self):
        return list(self.held)


class KindRegistryTest(unittest.TestCase):
    def test_a_registered_kind_is_judged_and_delivered(self):
        relay = NeighbourRelay(FakeCore(), ReplyRouter(FakeCore()), lambda: None)
        kind = relay.add_kind(EchoKind())
        self.assertIs(relay.verify("report", b"ok1"), True)
        self.assertIs(relay.verify("report", b"no"), False)
        self.assertIsNone(relay.verify("report", b"boom"))  # a failing check strikes nobody
        self.assertEqual(relay.verify("audit", b"ok"), STALE)  # still not carried
        relay.on_piece("00", "report", b"ok1")
        relay.on_piece("01", "report", b"okbad")
        self.assertEqual(kind.delivered, [b"ok1"])
        self.assertEqual((relay.stats["report_in"], relay.stats["report_refused"]), (1, 1))

    def test_a_kind_is_registered_once_and_never_replaces_tickets(self):
        relay = NeighbourRelay(FakeCore(), ReplyRouter(FakeCore()), lambda: None)
        relay.add_kind(EchoKind())
        with self.assertRaises(ValueError):
            relay.add_kind(EchoKind())
        with self.assertRaises(ValueError):
            relay.add_kind(EchoKind("ticket"))

    def test_held_pieces_are_published(self):
        relay = NeighbourRelay(FakeCore(), ReplyRouter(FakeCore()), lambda: None)
        kind = relay.add_kind(EchoKind())
        kind.held = [b"ok-a", b"ok-b"]
        kind.held.append(b"no-c")  # its own check refuses it: never announced
        self.assertEqual(relay.publish_kinds(), 2)
        self.assertEqual(relay.publish_kinds(), 2)  # already stored: counted, not sent again
        self.assertEqual(relay.stats["report_held"], 2)


class PairCore:
    """One node's Core linked to a single neighbour; messages are pumped by the test."""

    def __init__(self, neighbour_id):
        self.neighbour_id = neighbour_id
        self.offers, self.replies = deque(), deque()
        self.other = None

    def call(self, method, args):
        if method == "getpgnworkpeers":
            return [self.neighbour_id]
        if method == "pgnworksend":
            peer, identity, reply, payload = args
            assert peer == self.neighbour_id and is_relay_frame(payload)
            message = {"peer": self.other.neighbour_id, "id": identity, "payload": payload}
            (self.other.replies if reply else self.other.offers).append(message)
            return True
        raise AssertionError(method)


class Node:
    def __init__(self, neighbour_id, grants=()):
        self.core = PairCore(neighbour_id)
        self.router = ReplyRouter(self.core)
        self.active = Active(grants)
        self.relay = NeighbourRelay(self.core, self.router, lambda: self.active)

    def pump(self):
        while self.core.offers:
            message = self.core.offers.popleft()
            answer = self.relay.offer(message["peer"], message["id"], message["payload"])
            self.core.call("pgnworksend", [message["peer"], message["id"], True, answer])
        while self.core.replies:
            self.router.route(self.core.replies.popleft())
        self.relay.step(wait=0)


class TicketTravelTest(unittest.TestCase):
    def travel(self, a, b):
        a.core.other, b.core.other = b.core, a.core
        for _ in range(20):
            a.pump()
            b.pump()

    def test_a_ticket_reaches_the_neighbour_frontier(self):
        a, b = Node(7, [make_grant()]), Node(9)
        self.travel(a, b)
        self.assertEqual([p["grants"] for p in b.active.frontier.received], [[asdict(make_grant())]])
        self.assertEqual(a.router.stats["unclaimed"] + b.router.stats["unclaimed"], 0)
        self.assertEqual((a.router.pending(), b.router.pending()), (0, 0))
        self.assertEqual(a.relay.stats["tickets_held"], 1)

    def test_a_forged_ticket_stops_at_the_neighbour(self):
        a, b = Node(7, [make_grant()]), Node(9)
        b.active.frontier.signature_ok = False
        self.travel(a, b)
        self.assertEqual(b.active.frontier.received, [])
        self.assertEqual(b.relay.relay.stats["invalid"], 1)
        self.assertEqual(b.relay.relay.snapshot()["pieces"], 0)

    def test_an_expired_ticket_is_refused_without_strike(self):
        a, b = Node(7, [make_grant()]), Node(9)
        b.active.scope = Scope(GENESIS, EPOCH, HEAD, DEADLINE)
        self.travel(a, b)
        self.assertEqual(b.active.frontier.received, [])
        self.assertEqual((b.relay.relay.stats["stale"], b.relay.relay.stats["invalid"]), (1, 0))
        self.assertEqual(len(b.relay.relay._peers[9].strikes), 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
