"""Dispatch bounded Work requests received from Core's existing peer links."""

from http import HTTPStatus
from hashlib import sha256
import json
import re
from secrets import token_hex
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
        status, value = work_operation_result(lambda: gateway.native_work_identity(identity, session_lookup()))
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


def call_work_peer(rpc, peer, route, payload, *, timeout=1.5, identity=None):
    identity = token_hex(16) if identity is None else identity
    if not isinstance(identity, str) or REQUEST_ID.fullmatch(identity) is None:
        raise ValueError("Invalid Work request identity")
    frame = json.dumps({"id": identity, "route": route, "payload": payload},
                       ensure_ascii=True, separators=(",", ":"), allow_nan=False)
    if len(frame) > MAX_FRAME:
        raise ValueError("Work request exceeds the native peer limit")
    if rpc.call("pgnworksend", [peer, identity, False, frame]) is not True:
        raise TimeoutError("Work peer is unavailable")
    until = monotonic() + timeout
    while (remaining := until - monotonic()) > 0:
        reply = rpc.call("pgnworkpoll", [True, min(250, max(1, int(remaining * 1000))), peer, identity])
        if reply is None:
            continue
        if (type(reply) is not dict or set(reply) != {"peer", "id", "payload"} or reply["peer"] != peer
                or reply["id"] != identity or not isinstance(reply["payload"], str)
                or len(reply["payload"].encode("utf-8")) > MAX_FRAME):
            raise ValueError("Work response does not belong to this peer request")
        result = json.loads(reply["payload"], object_pairs_hook=_distinct_object, parse_constant=_reject_constant)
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


def _encode_reply(identity, status, payload):
    return json.dumps({"id": identity, "status": status, "payload": payload},
                      separators=(",", ":"), ensure_ascii=True, allow_nan=False).encode("ascii")
