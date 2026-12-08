"""Work frames exchanged over Core's peer links are parsed strictly on both sides.

native_work_transport.py carries audit offers, takes, replies and identity checks
between full nodes. Every frame comes from another node, so these tests send it
malformed frames and replies and check that each one ends in a clean refusal:
None on the serving side, ValueError or TimeoutError on the calling side, never
another exception that a caller does not expect (before the fix, a reply nested
deep enough raised RecursionError through the native audit peer search).
(Code audit I13: native_work_transport had no test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_native_work_transport.py
"""
import json
import os
from pathlib import Path
import sys
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from light_gateway import HeadChanged  # noqa: E402
import native_work_transport as transport  # noqa: E402
from native_work_transport import (IDENTITY_ROUTE, MAX_FRAME, STATUS_ROUTE, ReplyRouter, call_work_peer,  # noqa: E402
                                   connection_session, dispatch_work_frame, work_identity_challenge)

ID = "0123456789abcdef0123456789abcdef"
SESSION = "7a" * 32


class Gateway:
    def __init__(self):
        self.calls = []

    def status(self):
        self.calls.append("status")
        return {"schema": "status"}

    def planned_work(self, payload):
        self.calls.append(("planned_work", payload))
        return {"schema": "work", "echo": payload}

    def native_work_identity(self, identity, session):
        self.calls.append(("identity", identity, session))
        return {"schema": "identity"}


def frame(**changes):
    value = {"id": ID, "route": STATUS_ROUTE, "payload": {}}
    value.update(changes)
    return json.dumps(value).encode()


def decode(response):
    return json.loads(response)


class Dispatch(unittest.TestCase):
    def setUp(self):
        self.gateway = Gateway()

    def dispatch(self, raw, expected=ID, session_lookup=None):
        return dispatch_work_frame(self.gateway, raw, expected, session_lookup=session_lookup)

    def test_status(self):
        self.assertEqual(decode(self.dispatch(frame())), {"id": ID, "status": 200, "payload": {"schema": "status"}})

    def test_a_work_route_gets_its_payload(self):
        answer = decode(self.dispatch(frame(route="/v1/planned-work", payload={"a": 1})))
        self.assertEqual(answer["payload"], {"schema": "work", "echo": {"a": 1}})

    def test_identity_needs_the_connection_session(self):
        self.assertEqual(decode(self.dispatch(frame(route=IDENTITY_ROUTE)))["status"], 404)
        answer = decode(self.dispatch(frame(route=IDENTITY_ROUTE), session_lookup=lambda: SESSION))
        self.assertEqual(answer["status"], 200)
        self.assertEqual(self.gateway.calls, [("identity", ID, SESSION)])

    def test_malformed_frames_get_no_answer(self):
        frames = {"not bytes": "{}", "empty": b"", "too long": b" " * (MAX_FRAME + 1), "not json": b"<x>",
                  "bad utf-8": b"\xff", "deep": b"[" * 5000 + b"]" * 5000, "list": b"[]",
                  "duplicate key": b'{"id":"%s","id":"%s","route":"/v1/status","payload":{}}' % (ID.encode(), ID.encode()),
                  "NaN": b'{"id":"%s","route":"/v1/status","payload":{"x":NaN}}' % ID.encode(),
                  "extra key": frame(extra=1), "upper-case id": frame(id=ID.upper()), "short id": frame(id=ID[:-1]),
                  "another id": frame(id="f" * 32), "route not text": frame(route=1),
                  "payload not object": frame(payload=[])}
        for name, raw in frames.items():
            with self.subTest(frame=name):
                self.assertIsNone(self.dispatch(raw))
        self.assertEqual(self.gateway.calls, [])

    def test_unknown_or_unserved_routes(self):
        for route in ("/v1/nothing", "/v1/prepare", "/v1/compact-audit-take", "/v1/status/"):
            with self.subTest(route=route):
                answer = decode(self.dispatch(frame(route=route)))
                self.assertEqual((answer["status"], answer["payload"]["error"]), (404, "capability_unavailable"))

    def test_status_with_a_payload_is_not_served(self):
        self.assertEqual(decode(self.dispatch(frame(payload={"x": 1})))["status"], 404)

    def test_gateway_refusals_keep_their_status(self):
        def head_changed(payload):
            raise HeadChanged("x")
        self.gateway.planned_work = head_changed
        answer = decode(self.dispatch(frame(route="/v1/planned-work")))
        self.assertEqual((answer["status"], answer["payload"]["error"]), (409, "head_changed"))

    def test_an_answer_too_large_becomes_a_small_refusal(self):
        self.gateway.status = lambda: {"pad": "x" * MAX_FRAME}
        response = self.dispatch(frame())
        self.assertLessEqual(len(response), MAX_FRAME)
        self.assertEqual(decode(response)["payload"]["error"], "work_response_too_large")


class Rpc:
    """A Core that accepts every send and answers each poll from a list."""

    def __init__(self, replies=(), peers=()):
        self.replies = list(replies)
        self.peers = list(peers)
        self.sent = []

    def call(self, method, params):
        if method == "pgnworksend":
            self.sent.append(params)
            return True
        if method == "pgnworkpoll":
            return self.replies.pop(0) if self.replies else None
        if method == "getpeerinfo":
            return self.peers
        raise AssertionError(method)


def reply(payload, peer=3, identity=ID):
    text = payload if isinstance(payload, str) else json.dumps(payload)
    return {"peer": peer, "id": identity, "payload": text}


class Call(unittest.TestCase):
    def setUp(self):
        self.assertIsNone(transport.active_router())

    def call(self, *replies, timeout=0.3):
        return call_work_peer(Rpc(replies), 3, "/v1/planned-work", {"a": 1}, timeout=timeout, identity=ID)

    def test_a_good_reply(self):
        self.assertEqual(self.call(reply({"id": ID, "status": 200, "payload": {"ok": True}})), (200, {"ok": True}))

    def test_the_request_frame(self):
        rpc = Rpc([reply({"id": ID, "status": 200, "payload": {}})])
        call_work_peer(rpc, 3, "/v1/planned-work", {"a": 1}, identity=ID)
        peer, identity, is_reply, text = rpc.sent[0]
        self.assertEqual((peer, identity, is_reply), (3, ID, False))
        self.assertEqual(json.loads(text), {"id": ID, "route": "/v1/planned-work", "payload": {"a": 1}})

    def test_no_reply_is_a_timeout(self):
        with self.assertRaises(TimeoutError):
            self.call(timeout=0.05)

    def test_bad_request_identity_or_size(self):
        for identity in ("x", ID.upper(), 5):
            with self.subTest(identity=identity), self.assertRaises(ValueError):
                call_work_peer(Rpc(), 3, "/v1/x", {}, identity=identity)
        with self.assertRaises(ValueError):
            call_work_peer(Rpc(), 3, "/v1/x", {"pad": "x" * MAX_FRAME}, identity=ID)

    def test_hostile_replies_are_value_errors(self):
        good = {"id": ID, "status": 200, "payload": {}}
        replies = {"not object": [1], "extra key": {**reply(good), "x": 1}, "other peer": reply(good, peer=4),
                   "other id": reply(good, identity="f" * 32), "payload not text": {**reply(good), "payload": {}},
                   "too long": reply(" " * (MAX_FRAME + 1)), "not json": reply("<x>"),
                   "deep": reply("[" * 30000 + "]" * 30000), "duplicate key": reply('{"id":"%s","id":"%s"}' % (ID, ID)),
                   "NaN": reply('{"id":"%s","status":200,"payload":{"x":NaN}}' % ID),
                   "result list": reply([]), "result other id": reply({**good, "id": "f" * 32}),
                   "status text": reply({**good, "status": "200"}), "status bool": reply({**good, "status": True}),
                   "status 199": reply({**good, "status": 199}), "status 600": reply({**good, "status": 600}),
                   "payload list": reply({**good, "payload": []}), "extra result key": reply({**good, "x": 1})}
        for name, value in replies.items():
            with self.subTest(reply=name), self.assertRaises(ValueError):
                self.call(value)


class Sessions(unittest.TestCase):
    def test_only_an_encrypted_link_with_a_canonical_session(self):
        peers = [{"id": 3, "transport_protocol_type": "v1", "session_id": SESSION},
                 {"id": 3, "transport_protocol_type": "v2", "session_id": "0" * 64},
                 {"id": 3, "transport_protocol_type": "v2", "session_id": SESSION.upper()},
                 {"id": 3, "transport_protocol_type": "v2", "session_id": 5},
                 {"id": 4, "transport_protocol_type": "v2", "session_id": SESSION}]
        self.assertIsNone(connection_session(Rpc(peers=peers), 3))
        peers.append({"id": 3, "transport_protocol_type": "v2", "session_id": SESSION})
        self.assertEqual(connection_session(Rpc(peers=peers), 3), SESSION)

    def test_the_identity_challenge_needs_a_canonical_request_id(self):
        arguments = ("11" * 32, "22" * 32, "33" * 32, "0014" + "ab" * 20)
        self.assertTrue(work_identity_challenge(*arguments, ID, SESSION))
        for identity in ("x", ID.upper(), None):
            with self.subTest(identity=identity), self.assertRaises(ValueError):
                work_identity_challenge(*arguments, identity, SESSION)

    def test_the_identity_challenge_binds_the_session_and_request(self):
        arguments = ("11" * 32, "22" * 32, "33" * 32, "0014" + "ab" * 20)
        base = work_identity_challenge(*arguments, ID, SESSION)
        self.assertNotEqual(base, work_identity_challenge(*arguments, "f" * 32, SESSION))
        self.assertNotEqual(base, work_identity_challenge(*arguments, ID, "88" * 32))


class Router(unittest.TestCase):
    def setUp(self):
        self.now = [100.0]
        self.router = ReplyRouter(Rpc(), clock=lambda: self.now[0])

    def test_a_reply_goes_once_to_its_registrant(self):
        got = []
        self.router.expect(3, ID, got.append)
        self.assertTrue(self.router.route(reply({})))
        self.assertFalse(self.router.route(reply({})))
        self.assertEqual(len(got), 1)
        self.assertEqual(self.router.stats["delivered"], 1)
        self.assertEqual(self.router.stats["unclaimed"], 1)

    def test_one_registration_per_exchange(self):
        self.router.expect(3, ID, lambda message: None)
        with self.assertRaises(ValueError):
            self.router.expect(3, ID, lambda message: None)

    def test_malformed_replies_are_counted(self):
        for message in (None, [], {"peer": 3}, {"peer": "3", "id": ID, "payload": ""}, {"peer": 3, "id": 1, "payload": ""}):
            with self.subTest(message=message):
                self.assertFalse(self.router.route(message))
        self.assertEqual(self.router.stats["bad_reply"], 5)

    def test_a_failing_callback_does_not_escape(self):
        def broken(message):
            raise KeyError("x")
        self.router.expect(3, ID, broken)
        self.assertTrue(self.router.route(reply({})))
        self.assertEqual(self.router.stats["errors"], 1)

    def test_registrations_expire(self):
        self.router.expect(3, ID, lambda message: None, lifetime=5)
        self.router.sweep(104.9)
        self.assertEqual(self.router.pending(), 1)
        self.router.sweep(105.0)
        self.assertEqual(self.router.pending(), 0)
        self.assertEqual(self.router.stats["expired"], 1)

    def test_a_core_without_the_work_api_stops_the_router(self):
        class NoApi:
            def call(self, method, params):
                error = RuntimeError("Method not found")
                error.code = -32601
                raise error
        self.assertFalse(ReplyRouter(NoApi()).poll_once())


if __name__ == "__main__":
    unittest.main(verbosity=1)
