"""Banc 64: local TCP accepts the request while Core is unavailable."""

from contextlib import ExitStack
from http.client import HTTPConnection
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from threading import Event, Thread
from time import perf_counter, time
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch


SRC = Path(__file__).resolve().parents[1] / "src"
sys.path[:0] = [str(SRC / part) for part in ("engine/gold", "protocol", "engine/runtime_host")]

import light_work_client as work  # noqa: E402
from gold_chain_rules import SELF_RESERVATION_RULES  # noqa: E402
from self_reservations import HOUR, SelfReservation, lane_request  # noqa: E402


CHAIN = "a" * 64
HEAD = "b" * 64
OWNER = "0014" + "11" * 20
PIN = "1" * 64
SIGNATURE = "U3ludGhldGljIGZpeHR1cmU="
READ_LIMIT = 0.2
RESERVED_PORTS = {8443, 31569, 31570}
REPORT = "/v1/planned-report"
END = "/v1/self-reservation-end"
AUDIT = "/v1/open-audit-work"
TAKE = "/v1/compact-audit-take"
OFFER = "/v1/self-reservation-offer"
DEPOSIT = "/v1/self-reservation"
PLAN = "/v1/planned-work"
STATUS = "/v1/status"


class PinnedSocket:
    def __init__(self, socket):
        self.socket = socket

    def getpeercert(self, binary_form=False):
        return b"loopback fixture certificate marker"

    def __getattr__(self, name):
        return getattr(self.socket, name)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        self.respond(self.server.reply(self.path, None))

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        self.server.requests.append((self.path, body))
        mode = self.server.failures.get(self.path)
        if mode == "stall":
            self.server.release.wait(5)
            self.close_connection = True
            return
        response = self.server.reply(self.path, json.loads(body))
        if mode == "no-report":
            response["end"] = dict(kept=False, refusal="no-report")
        elif mode == "backdated":
            response["reservation"] = dict(kept=False, refusal="backdated", time=int(time()))
        elif mode == "reservation-refused":
            response["reservation"] = dict(kept=False, refusal="full")
        self.respond(response)

    def respond(self, payload):
        body = json.dumps(payload).encode("ascii")
        self.server.replies.append((self.path, payload))
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


class Node:
    def __init__(self, name, reply, *, listening):
        self.name = name
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler, bind_and_activate=False)
        try:
            self.server.server_bind()
            self.port = self.server.server_port
            if self.port in RESERVED_PORTS:
                raise RuntimeError("Unexpected reserved test port")
            if listening:
                self.server.server_activate()
        except BaseException:
            self.server.server_close()
            raise
        self.server.reply = reply
        self.server.requests = []
        self.server.replies = []
        self.server.failures = {}
        self.server.release = Event()
        self.worker = None
        if listening:
            self.worker = Thread(target=self.server.serve_forever, kwargs={"poll_interval": 0.01}, daemon=True)
            self.worker.start()

    def close(self):
        self.server.release.set()
        if self.worker is not None:
            self.server.shutdown()
            self.worker.join()
        self.server.server_close()

    @property
    def origin(self):
        return f"https://127.0.0.1:{self.port}"

    @property
    def requests(self):
        return [(route, json.loads(body)) for route, body in self.wire_requests]

    @property
    def wire_requests(self):
        return self.server.requests


class NodeDown(unittest.TestCase):
    def setUp(self):
        self.stack = ExitStack()
        self.addCleanup(self.stack.close)
        self.received = []
        self.now = int(time())
        self.piece = SelfReservation(CHAIN, OWNER, 23, lane_request(CHAIN, CHAIN, 23),
                                     self.now + HOUR, "01" * 16, SIGNATURE)
        self.report = SimpleNamespace(chain=CHAIN, owner=OWNER, round_index=0, request=self.piece.request,
                                      range_number=self.piece.range, assigned_ticket=self.piece.lease_wire(),
                                      count_root="c" * 64, scientific_root="d" * 64, identity=b"\x05" * 32)

    def start_nodes(self, *, first_listening=True):
        nodes = []
        for name in "ABC":
            node = Node(name, self.good_reply, listening=first_listening or name != "A")
            self.stack.callback(node.close)
            nodes.append(node)
        self.a, self.b, self.c = nodes
        ports = {node.port for node in nodes}
        self.names = {node.port: node.name for node in nodes}
        stack = self.stack

        class LocalConnection(HTTPConnection):
            def __init__(self, host, port, *, timeout=None, context=None):
                if host != "127.0.0.1" or port not in ports:
                    raise AssertionError("Unexpected destination outside this loopback fixture")
                super().__init__(host, port, timeout=timeout)
                stack.callback(self.close)

            def connect(self):
                super().connect()
                self.sock = PinnedSocket(self.sock)

        for target, value in (("HTTPSConnection", LocalConnection), ("certificate_key_pin", lambda _: PIN),
                              ("READ_TIMEOUT_SECONDS", READ_LIMIT), ("rules_for", lambda _: SELF_RESERVATION_RULES)):
            stack.enter_context(patch.object(work, target, value))
        self.client = self.new_client()
        self.primary = self.client.preferred_gateway
        self.started = perf_counter()

    def new_client(self):
        return work.LightWorkClient(self.a.origin, CHAIN, PIN, timeout=READ_LIMIT,
                                    fallbacks=[(node.origin, PIN) for node in (self.b, self.c)],
                                    observe_exchange=self.record_exchange)

    def record_exchange(self, host, port, seconds, refused, *, route):
        self.received.append((self.names[port], route, seconds, refused, perf_counter() - self.started))

    def trace(self, route):
        exchanges = [(node, seconds, refused, end) for node, name, seconds, refused, end in self.received
                     if name == route]
        events = [(node, round(seconds, 3), refused) for node, seconds, refused, _ in exchanges]
        elapsed = {}
        for node, _, refused, end in exchanges:
            if not refused:
                elapsed.setdefault(node, round(end, 3))
        writes = [sum(name == route for name, _ in node.wire_requests) for node in (self.a, self.b, self.c)]
        print(f"\n{route}: {events}; first valid reply by node (s): {elapsed}; A/B/C POSTs: {writes}", flush=True)
        return events

    def good_reply(self, route, payload):
        result = dict(genesis=CHAIN, head_hash=HEAD, head_height=42, ready=True)
        if route == STATUS:
            result.update(schema="PGN_LIGHT_STATUS_V1", compact_audit_worker_leases=True)
        elif route == REPORT:
            result.update(schema="PGN_LIGHT_PLANNED_WORK_V1", report_staged=True,
                          work=dict(anchor=CHAIN, request_id=self.report.request, range=str(self.piece.range)),
                          count_root=self.report.count_root, scientific_root=self.report.scientific_root)
        elif route == END:
            result.update(schema=work.DOOR_SCHEMA, end=dict(kept=True))
        elif route == OFFER:
            result.update(schema=work.DOOR_SCHEMA, offer=dict(anchor=CHAIN, range=str(self.piece.range),
                                                             request=self.piece.request, time=self.now))
        elif route == DEPOSIT:
            piece = payload["reservation"]
            result.update(schema=work.DOOR_SCHEMA,
                          reservation=dict(kept=True, range=piece["range"], deadline=piece["deadline"]))
        elif route == PLAN:
            ticket = self.piece.ticket_hex()
            result.update(schema="PGN_LIGHT_PLANNED_WORK_V1",
                          work=dict(genesis=CHAIN, anchor=CHAIN, range=str(self.piece.range), start="0", end="1",
                                    request_id=self.piece.request, ticket_id=bytes.fromhex(ticket)[::-1].hex(),
                                    ticket=ticket, assigned_ticket=payload["assigned_ticket"], issued_round=0))
        elif route == AUDIT:
            result.update(schema="PGN_LIGHT_OPEN_AUDIT_V1", answer=[], to_open=[], settled=[], audited=[])
        elif route == TAKE:
            result.update(schema="PGN_LIGHT_COMPACT_AUDIT_V1", worker=payload["worker"], jobs=[])
        else:
            raise AssertionError(f"Unexpected route {route}")
        return result

    def test_self_signed_report_already_reaches_next_gateway(self):
        self.start_nodes()
        self.a.server.failures[REPORT] = "stall"
        receipt = self.client.stage_compact_report(CHAIN, HEAD, self.report, SIGNATURE)
        self.assertTrue(receipt["report_staged"])
        self.assertEqual(len(self.a.wire_requests), 1)
        self.assertEqual(self.b.wire_requests, self.a.wire_requests)
        self.assertEqual([node for node, *_ in self.trace(REPORT)], ["A", "B"])
        self.assertEqual(self.c.requests, [])

    def test_lease_end_reaches_the_other_door_with_the_same_message(self):
        self.start_nodes()
        self.a.server.failures[END] = "stall"
        self.b.server.failures[END] = "no-report"
        self.client.END_RETRIES = (0, 0, 0, 0)
        signer = Mock(return_value=SIGNATURE)
        self.client._door_signer = signer
        worker = self.client._door_end(self.report, HEAD, self.primary)
        self.assertIsNotNone(worker)
        worker.join(timeout=3)
        self.assertFalse(worker.is_alive())
        self.assertEqual([node for node, *_ in self.trace(END)], ["A", "B", "C"])
        request = (END, {"end": work.LeaseEnd(self.piece, self.report.identity[::-1].hex(), SIGNATURE).wire()})
        self.assertEqual(self.a.requests, [request])
        self.assertEqual(self.b.wire_requests, self.a.wire_requests)
        self.assertEqual(self.c.wire_requests, self.a.wire_requests)
        self.assertEqual(self.b.server.replies[0][1]["end"], {"kept": False, "refusal": "no-report"})
        self.assertIs(self.c.server.replies[0][1]["end"]["kept"], True)
        signer.assert_called_once()

    def test_open_audit_work_reaches_next_gateway_when_connect_fails(self):
        self.start_nodes(first_listening=False)
        lookup = dict(actor=OWNER, reports=[], signature=SIGNATURE)
        try:
            result = self.client.exchange_open_audit(HEAD, "work", lookup)
        finally:
            events = self.trace(AUDIT)
        self.assertTrue(result["ready"])
        self.assertEqual([node for node, *_ in events], ["A", "B"])
        self.assertEqual(self.a.requests, [])
        self.assertEqual(self.b.requests, [(AUDIT, dict(lookup, head_hash=HEAD))])
        self.assertEqual(self.c.requests, [])

    def test_kept_connection_does_not_repeat_audit_after_a_lost_reply(self):
        self.start_nodes()
        self.assertTrue(self.client.status()["ready"])
        self.a.server.failures[AUDIT] = "stall"
        lookup = dict(actor=OWNER, reports=[], signature=SIGNATURE)
        with self.assertRaises(work.WorkServiceUnavailable):
            self.client.exchange_open_audit(HEAD, "work", lookup)
        self.assertEqual([node for node, *_ in self.trace(AUDIT)], ["A"])
        self.assertEqual(self.a.requests, [(AUDIT, dict(lookup, head_hash=HEAD))])
        self.assertEqual(self.b.requests, [])
        self.assertEqual(self.c.requests, [])

    def test_open_audit_work_stops_if_the_alternate_loses_its_reply(self):
        self.start_nodes(first_listening=False)
        self.b.server.failures[AUDIT] = "stall"
        lookup = dict(actor=OWNER, reports=[], signature=SIGNATURE)
        with self.assertRaises(work.WorkServiceUnavailable):
            self.client.exchange_open_audit(HEAD, "work", lookup)
        self.assertEqual([node for node, *_ in self.trace(AUDIT)], ["A", "B"])
        self.assertEqual(self.a.requests, [])
        self.assertEqual(self.b.requests, [(AUDIT, dict(lookup, head_hash=HEAD))])
        self.assertEqual(self.c.requests, [])

    def test_reservation_reaches_next_gateway_without_resigning(self):
        self.start_nodes()
        self.a.server.failures[DEPOSIT] = "stall"
        tickets = SimpleNamespace(proven_golds=lambda: ())
        try:
            result = self.client._door_deposit(tickets, self.piece, self.primary, HEAD, self.now, fresh=True)
        finally:
            events = self.trace(DEPOSIT)
        self.assertEqual(result, self.piece)
        self.assertEqual([node for node, *_ in events], ["A", "B"])
        self.assertEqual(self.a.requests, [(DEPOSIT, dict(head_hash=HEAD, reservation=self.piece.wire()))])
        self.assertEqual(self.b.wire_requests, self.a.wire_requests)
        self.assertIs(self.b.server.replies[0][1]["reservation"]["kept"], True)
        self.assertEqual(self.client._ticket_doors[self.piece.digest()], self.client._endpoint(self.b.origin, PIN))
        self.assertEqual(self.c.requests, [])

    def test_pending_reservation_survives_restart_and_refusal_without_resigning(self):
        self.start_nodes()
        self.a.server.failures[DEPOSIT] = "stall"
        self.b.server.failures[DEPOSIT] = "reservation-refused"
        self.c.server.failures[DEPOSIT] = "reservation-refused"
        folder = Path(self.stack.enter_context(TemporaryDirectory()))
        signer = Mock(return_value=SIGNATURE)
        args = (dict(head_hash=HEAD), CHAIN, OWNER, signer, folder, {})
        deposit = self.client._door_deposit

        def verify_checkpoint(tickets, piece, *request, **options):
            saved = work.LightReservations(folder, CHAIN, OWNER)
            self.assertTrue(saved.pending)
            self.assertEqual(saved.current(CHAIN, self.now), piece)
            return deposit(tickets, piece, *request, **options)

        with patch.object(self.client, "_door_deposit", verify_checkpoint):
            with self.assertRaises(work.WorkServiceUnavailable):
                self.client._door_planned_work(*args)

        restarted = self.new_client()
        with self.assertRaises(work.WorkServiceUnavailable):
            restarted._door_planned_work(*args)
        saved = work.LightReservations(folder, CHAIN, OWNER)
        pending = saved.current(CHAIN, self.now)
        self.assertTrue(saved.pending)
        self.assertIsNotNone(pending)
        self.assertEqual([node for node, route, *_ in self.received if route == DEPOSIT], ["A", "B", "C"] * 2)
        self.assertEqual([route for route, _ in self.a.requests], [OFFER, DEPOSIT, DEPOSIT])
        self.assertEqual([route for route, _ in self.b.requests], [DEPOSIT, DEPOSIT])
        self.assertEqual([route for route, _ in self.c.requests], [DEPOSIT, DEPOSIT])

        del self.a.server.failures[DEPOSIT]
        restarted._preferred = restarted._endpoint(self.b.origin, PIN)
        replay_start = len(self.received)
        quote = restarted._door_planned_work(*args)
        self.assertEqual(quote["assigned_ticket"], pending.lease_wire())
        self.assertEqual([(node, route) for node, route, *_ in self.received[replay_start:]],
                         [("B", DEPOSIT), ("A", DEPOSIT), ("A", PLAN)])
        saved = work.LightReservations(folder, CHAIN, OWNER)
        self.assertFalse(saved.pending)
        self.assertEqual(saved.current(CHAIN, self.now), pending)
        first_deposit = self.a.wire_requests[1][1]
        self.assertEqual(json.loads(first_deposit), dict(head_hash=HEAD, reservation=pending.wire()))
        for node, writes in ((self.a, 3), (self.b, 3), (self.c, 2)):
            deposits = [body for route, body in node.wire_requests if route == DEPOSIT]
            self.assertEqual(deposits, [first_deposit] * writes)
        self.assertEqual([route for route, _ in self.a.requests], [OFFER, DEPOSIT, DEPOSIT, DEPOSIT, PLAN])
        self.assertEqual([route for route, _ in self.b.requests], [DEPOSIT, DEPOSIT, DEPOSIT])
        self.assertEqual([route for route, _ in self.c.requests], [DEPOSIT, DEPOSIT])
        signer.assert_called_once()

    def test_a_lost_deposit_never_stops_the_card_until_its_hour(self):
        """The first node is gone for good, its receipt with it; two minutes later the others never saw the piece."""
        for refusal, age in (("backdated", 130), ("reservation-refused", 25)):
            with self.subTest(refusal=refusal):
                self.received = []
                self.start_nodes()
                for node in (self.a, self.b, self.c):
                    node.server.failures[DEPOSIT] = "stall"
                folder = Path(self.stack.enter_context(TemporaryDirectory()))
                signer = Mock(return_value=SIGNATURE)
                args = (dict(head_hash=HEAD), CHAIN, OWNER, signer, folder, {})
                places = work.CardPlaces(folder, 0, CHAIN, OWNER)
                self.stack.enter_context(patch.object(work.LightWorkClient, "_card_places", lambda *_: places))
                present, self.now = self.now, self.now - age  # the first node's clock is right too
                with patch.object(work, "time", lambda: self.now):
                    with self.assertRaises(work.WorkServiceUnavailable):
                        self.client._door_planned_work(*args)
                self.now = present
                lost = work.LightReservations(folder, CHAIN, OWNER)
                self.assertTrue(lost.pending)
                first = lost.piece
                self.assertTrue(places.mine(first))
                for node in (self.b, self.c):
                    node.server.failures[DEPOSIT] = refusal
                seen = []

                def answer(route, payload, usual=self.good_reply):
                    if route == DEPOSIT:
                        seen.append(payload["reservation"]["deadline"])
                        for node in (self.b, self.c):
                            if len(seen) >= 2:
                                node.server.failures.pop(DEPOSIT, None)
                    return usual(route, payload)

                for node in (self.b, self.c):
                    node.server.reply = answer
                quote = self.new_client()._door_planned_work(*args)
                saved = work.LightReservations(folder, CHAIN, OWNER)
                self.assertFalse(saved.pending)
                self.assertNotEqual(quote["assigned_ticket"], first.lease_wire())
                self.assertEqual(quote["assigned_ticket"], saved.piece.lease_wire())
                self.assertEqual(signer.call_count, 2)
                # The first node comes back and shows the lost ticket: still this card's own, and over.
                self.assertTrue(work.CardPlaces(folder, 0, CHAIN, OWNER).mine(first))
                self.assertEqual({key: row[3] for key, row in places.signed.items()},
                                 {first.generation: True, saved.piece.generation: False})

    def test_compact_take_with_lost_reply_is_not_sent_to_a_second_relay(self):
        self.start_nodes()
        self.assertTrue(self.client.status()["ready"])
        self.a.server.failures[TAKE] = "stall"
        payload = dict(worker="e" * 64, actor=OWNER, limit=1, local=[], signature=SIGNATURE)
        with self.assertRaises(work.WorkServiceUnavailable):
            self.client.exchange_compact_audit(HEAD, "take", payload, gateway=self.primary)
        self.assertEqual([node for node, *_ in self.trace(TAKE)], ["A"])
        self.assertEqual(self.a.requests, [(TAKE, dict(payload, head_hash=HEAD))])
        self.assertEqual(self.b.requests, [])
        self.assertEqual(self.c.requests, [])
