"""Dispatch bounded Work requests received from Core's existing peer links."""

from http import HTTPStatus
from hashlib import sha256
import json
import re
from secrets import token_hex
import threading
from time import monotonic

from loopback_http import POST_OPERATIONS, _distinct_object, _reject_constant, work_operation_result
from ticket_intent import _id, _script, scoped_audit_challenge
from active_frontier import ROUTE as ACTIVE_GRANTS_ROUTE


MAX_FRAME = 64 * 1024
REQUEST_ID = re.compile(r"[0-9a-f]{32}\Z")
STATUS_ROUTE = "/v1/status"
IDENTITY_ROUTE = "/v1/work-identity"
IDENTITY_SCHEMA = "PGN_NATIVE_WORK_IDENTITY_V1"
WORK_ROUTES = frozenset({
    "/v1/planned-work", "/v1/planned-report", "/v1/late-audit-challenge",
    "/v1/compact-audit-offer", "/v1/compact-audit-take", "/v1/compact-audit-reply",
    "/v1/compact-receipts-stage", "/v1/audit-payment-votes",
})


def dispatch_work_frame(gateway, raw, expected_id, *, session_lookup=None):
    if not isinstance(raw, bytes) or not 0 < len(raw) <= MAX_FRAME:
        return None
    try:
        frame = json.loads(raw.decode("utf-8"), object_pairs_hook=_distinct_object,
                           parse_constant=_reject_constant)
    except (ValueError, RecursionError):
        return None
    if type(frame) is not dict or set(frame) != {"id", "route", "payload"}:
        return None
    identity, route, payload = frame["id"], frame["route"], frame["payload"]
    if (type(identity) is not str or REQUEST_ID.fullmatch(identity) is None or identity != expected_id
            or type(route) is not str or type(payload) is not dict):
        return None
    if route == STATUS_ROUTE and not payload:
        status, value = work_operation_result(gateway.status)
    elif route == IDENTITY_ROUTE and not payload and session_lookup is not None:
        def native_work_identity():
            return gateway.native_work_identity(identity, session_lookup())
        status, value = work_operation_result(native_work_identity)
    elif route == "/v1/owned-peer-audit-take" and hasattr(gateway, "native_peer_audit_take"):
        status, value = work_operation_result(gateway.native_peer_audit_take, payload)
    elif route == ACTIVE_GRANTS_ROUTE and hasattr(gateway, "native_peer_active_grants") and session_lookup is not None:
        if session_lookup() is None:
            status, value = HTTPStatus.BAD_REQUEST, {"schema": "PGN_LIGHT_ERROR_V1", "error": "work_session_unavailable"}
        else:
            try:
                status, value = work_operation_result(gateway.native_peer_active_grants, payload)
            except ValueError:
                status, value = HTTPStatus.BAD_REQUEST, {"schema": "PGN_LIGHT_ERROR_V1", "error": "invalid_scope"}
    elif route in WORK_ROUTES and (operation := getattr(gateway, POST_OPERATIONS[route], None)) is not None:
        status, value = work_operation_result(operation, payload)
    else:
        status = HTTPStatus.NOT_FOUND
        value = {"schema": "PGN_LIGHT_ERROR_V1", "error": "capability_unavailable"}
    return work_reply(identity, status, value)


def work_reply(identity, status, value):
    response = _encode_reply(identity, status, value)
    if len(response) > MAX_FRAME:
        return _encode_reply(identity, HTTPStatus.SERVICE_UNAVAILABLE,
                             {"schema": "PGN_LIGHT_ERROR_V1", "error": "work_response_too_large"})
    return response


def connection_session(rpc, peer):
    for candidate in rpc.call("getpeerinfo", []):
        session = candidate.get("session_id")
        if (candidate.get("id") == peer and candidate.get("transport_protocol_type") == "v2"
                and isinstance(session, str) and len(session) == 64):
            try:
                _id(session)
            except ValueError:
                continue
            return session
    return None


def work_identity_challenge(genesis, head, epoch, issuer, request_id, session):
    if not isinstance(request_id, str) or REQUEST_ID.fullmatch(request_id) is None:
        raise ValueError("Invalid Work identity request")
    transcript = (IDENTITY_SCHEMA.encode("ascii") + b"\x00" + _id(genesis) + _id(head) + _id(epoch)
                  + _script(issuer) + bytes.fromhex(request_id) + _id(session))
    return scoped_audit_challenge(genesis, sha256(transcript).hexdigest(), head, issuer)


class _Waiter:
    __slots__ = ("event", "message")

    def __init__(self):
        self.event = threading.Event()
        self.message = None

    def __call__(self, message):
        self.message = message
        self.event.set()


class ReplyRouter:
    """The single reader of replies to this node's own Work offers.

    Core keeps one reply queue per node; a reader that polls it unfiltered takes
    every reply. So while a router runs, it is the only one to poll replies:
    one thread waits in the Core (pgnworkpoll(True, 250)) and hands each reply
    to whoever registered its (peer, id) beforehand: call_work_peer, or the
    neighbour relay for its own exchanges. A reply nobody registered (a late
    one, or a stranger's) is counted, then dropped. Registrations end after
    their lifetime, so a lost reply never leaks memory.

    One router per engine process, hence per Core: while it runs, call_work_peer
    goes through it; otherwise call_work_peer polls its own reply as before.
    """
    POLL_MS = 250
    LIFETIME = 16.0  # Core exchange lifetime (15 s) plus a margin

    def __init__(self, rpc, *, clock=monotonic):
        self.rpc, self.clock = rpc, clock
        self._waiting = {}  # (peer, id) -> (callback, expires)
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._thread = None
        self._next_sweep = 0.0
        self.stats = dict.fromkeys(("delivered", "unclaimed", "expired", "bad_reply", "errors"), 0)

    # ------------------------------------------------------------ registration
    def expect(self, peer, identity, callback, lifetime=None):
        """Register (peer, id) before its offer is sent; callback(message) gets the reply once."""
        key = (peer, identity)
        expires = self.clock() + (self.LIFETIME if lifetime is None else lifetime)
        with self._lock:
            if key in self._waiting:
                raise ValueError("This Work exchange is already awaited")
            self._waiting[key] = (callback, expires)

    def forget(self, peer, identity):
        with self._lock:
            self._waiting.pop((peer, identity), None)

    def pending(self):
        with self._lock:
            return len(self._waiting)

    # ------------------------------------------------------------ polling
    def route(self, message):
        """Hand one polled reply to its registrant. Returns True when someone took it."""
        if (type(message) is not dict or set(message) != {"peer", "id", "payload"}
                or type(message["peer"]) is not int or type(message["id"]) is not str):
            with self._lock:
                self.stats["bad_reply"] += 1
            return False
        with self._lock:
            entry = self._waiting.pop((message["peer"], message["id"]), None)
            self.stats["unclaimed" if entry is None else "delivered"] += 1
        if entry is None:
            return False
        try:
            entry[0](message)
        except Exception:
            with self._lock:
                self.stats["errors"] += 1
        return True

    def sweep(self, now=None):
        now = self.clock() if now is None else now
        with self._lock:
            for key in [key for key, (_, expires) in self._waiting.items() if expires <= now]:
                del self._waiting[key]
                self.stats["expired"] += 1

    def poll_once(self):
        """One wait in the Core, at most POLL_MS. Returns False when the Core has no Work API."""
        started = monotonic()
        now = self.clock()
        if now >= self._next_sweep:
            self._next_sweep = now + 1.0
            self.sweep(now)
        try:
            message = self.rpc.call("pgnworkpoll", [True, self.POLL_MS])
        except Exception as error:
            if getattr(error, "code", None) == -32601:
                return False
            with self._lock:
                self.stats["errors"] += 1
            self._stop.wait(.25)
            return True
        if message is None or type(message) is not dict:
            # Disabled or older Core builds can return an empty poll immediately.
            self._stop.wait(max(0, self.POLL_MS / 1000 - (monotonic() - started)))
            return True
        self.route(message)
        return True

    def _run(self):
        global _ROUTER
        try:
            while not self._stop.is_set() and self.poll_once():
                pass
        finally:
            with _ROUTER_LOCK:
                if _ROUTER is self:
                    _ROUTER = None

    def start(self):
        """Start the polling thread and make call_work_peer use this router."""
        global _ROUTER
        with _ROUTER_LOCK:
            if _ROUTER is not None and _ROUTER is not self:
                raise RuntimeError("Another Work reply router is already running")
            _ROUTER = self
        self._stop.clear()
        self._thread = threading.Thread(target=self._run, name="gold-work-replies", daemon=True)
        self._thread.start()

    def stop(self, timeout=3.0):
        global _ROUTER
        with _ROUTER_LOCK:
            if _ROUTER is self:
                _ROUTER = None
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout)
            self._thread = None


_ROUTER = None
_ROUTER_LOCK = threading.Lock()


def active_router():
    """The running reply router of this process, or None."""
    return _ROUTER


def _await_reply(rpc, peer, identity, frame, timeout):
    router = _ROUTER
    if router is None:
        if rpc.call("pgnworksend", [peer, identity, False, frame]) is not True:
            raise TimeoutError("Work peer is unavailable")
        until = monotonic() + timeout
        while (remaining := until - monotonic()) > 0:
            reply = rpc.call("pgnworkpoll", [True, min(250, max(1, int(remaining * 1000))), peer, identity])
            if reply is not None:
                return reply
        return None
    waiter = _Waiter()
    # Registered before sending: a fast reply cannot reach the router first and be dropped.
    router.expect(peer, identity, waiter, lifetime=max(timeout, 0) + ReplyRouter.LIFETIME)
    try:
        if rpc.call("pgnworksend", [peer, identity, False, frame]) is not True:
            raise TimeoutError("Work peer is unavailable")
        waiter.event.wait(max(timeout, 0))
        return waiter.message
    finally:
        router.forget(peer, identity)


def call_work_peer(rpc, peer, route, payload, *, timeout=1.5, identity=None):
    identity = token_hex(16) if identity is None else identity
    if not isinstance(identity, str) or REQUEST_ID.fullmatch(identity) is None:
        raise ValueError("Invalid Work request identity")
    frame = json.dumps({"id": identity, "route": route, "payload": payload},
                       ensure_ascii=True, separators=(",", ":"), allow_nan=False)
    if len(frame) > MAX_FRAME:
        raise ValueError("Work request exceeds the native peer limit")
    reply = _await_reply(rpc, peer, identity, frame, timeout)
    if reply is not None:
        if (type(reply) is not dict or set(reply) != {"peer", "id", "payload"} or reply["peer"] != peer
                or reply["id"] != identity or not isinstance(reply["payload"], str)
                or len(reply["payload"].encode("utf-8")) > MAX_FRAME):
            raise ValueError("Work response does not belong to this peer request")
        try:
            result = json.loads(reply["payload"], object_pairs_hook=_distinct_object, parse_constant=_reject_constant)
        except RecursionError:
            # A peer's reply nested deep enough to exhaust the parser is refused like any other bad reply:
            # callers catch ValueError, and a RecursionError would escape them.
            raise ValueError("Invalid native Work response") from None
        if (type(result) is not dict or set(result) != {"id", "status", "payload"} or result["id"] != identity
                or type(result["status"]) is not int or not 200 <= result["status"] < 600
                or type(result["payload"]) is not dict):
            raise ValueError("Invalid native Work response")
        return result["status"], result["payload"]
    raise TimeoutError("Work peer did not answer the scoped request")


def verify_work_peer(rpc, peer, genesis, head, epoch, verify, *, timeout=1.5):
    session = connection_session(rpc, peer)
    if session is None:
        raise ValueError("Work peer has no encrypted native connection")
    identity = token_hex(16)
    status, answer = call_work_peer(rpc, peer, IDENTITY_ROUTE, {}, timeout=timeout, identity=identity)
    issuer = answer.get("issuer")
    if (status != HTTPStatus.OK or answer.get("schema") != IDENTITY_SCHEMA or answer.get("ready") is not True
            or (answer.get("genesis"), answer.get("head_hash"), answer.get("epoch")) != (genesis, head, epoch.identity)
            or issuer not in epoch.issuers or not isinstance(answer.get("signature"), str)
            or len(answer["signature"]) > 2048 or connection_session(rpc, peer) != session):
        raise ValueError("Work peer did not attest the accepted chain and current connection")
    message = work_identity_challenge(genesis, head, epoch.identity, issuer, identity, session)
    if not verify(issuer, answer["signature"], message):
        raise ValueError("Work peer returned an invalid issuer signature")
    return issuer


def work_overloaded(identity):
    return _encode_reply(identity, HTTPStatus.SERVICE_UNAVAILABLE,
                         {"schema": "PGN_LIGHT_ERROR_V1", "error": "work_queue_full"})


def work_rejected(identity):
    # Core holds an exchange slot until it gets an answer, so a refused offer is answered too.
    return _encode_reply(identity, HTTPStatus.BAD_REQUEST,
                         {"schema": "PGN_LIGHT_ERROR_V1", "error": "invalid_work_frame"})


def _encode_reply(identity, status, payload):
    return json.dumps({"id": identity, "status": status, "payload": payload},
                      separators=(",", ":"), ensure_ascii=True, allow_nan=False).encode("ascii")
