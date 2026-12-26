"""Private HTTP harness for exercising the light-miner gateway routes."""

from collections import Counter
from contextlib import contextmanager
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, HTTPServer
from gzip import compress
import json
import logging
import re
import threading
from time import monotonic

from autonomous_deposit import _MAX_SCRIPT
from gold_audit_proof import MAX_GOLD_CLAIM_HEX, MAX_GOLD_SCRIPT_BYTES
from gold_chain_rules import rules_for
from gold_publication import MAX_PROOF_HEX
from light_gateway import ActorOrRoundNotAssigned, CoreObservationError, HeadChanged, IdentityPlaceHeld, InvalidScope, RoundAlreadyAudited, SelfReservationNotAdmitted, TicketPlanInactive


MAX_BODY_BYTES = 4096
MAX_OPENING_BODY_BYTES = 131072 + MAX_BODY_BYTES
WORK_VIEW_COMPRESSION_MIN_BYTES = 8192
CONTENT_LENGTH = re.compile(r"0|[1-9][0-9]*")
JSON_TYPE = re.compile(r'application/json(?:[ \t]*;[ \t]*charset=(?:utf-8|"utf-8"))?',
                       re.IGNORECASE)
POST_OPERATIONS = {"/v1/reconcile": "reconcile", "/v1/prepare": "prepare", "/v1/audit-work": "audit_work",
                   "/v1/submit-report": "submit_report", "/v1/submit-ticket": "submit_ticket",
                   "/v1/submit-audit-commit": "submit_audit_commit", "/v1/ticket-work": "ticket_work",
                   "/v1/prepare-opening": "prepare_opening", "/v1/submit-opening": "submit_opening",
                   "/v1/wallet-coin": "wallet_coin", "/v1/wallet-submit": "wallet_submit",
                   "/v1/wallet-activity": "wallet_activity", "/v1/wallet-fee": "wallet_fee",
                   "/v1/planned-work": "planned_work", "/v1/planned-report": "planned_report",
                   "/v1/owned-work-reserve": "reserve_owned_work",
                   "/v1/owned-ticket-state": "owned_ticket_state",
                   "/v1/planned-audit-ticket": "planned_audit_ticket", "/v1/planned-audit-nonce": "planned_audit_nonce",
                   "/v1/planned-audit-state": "planned_audit_state", "/v1/planned-audit-message": "planned_audit_message",
                   "/v1/planned-owner-opening": "planned_owner_opening", "/v1/planned-owner-gold": "planned_owner_gold",
                   "/v1/planned-gold-work": "planned_gold_work", "/v1/planned-gold-submit": "planned_gold_submit",
                   "/v1/planned-gold-batch": "planned_gold_batch", "/v1/planned-gold-inclusion": "planned_gold_inclusion",
                   "/v1/gold-plan-approval": "stage_gold_plan_approval",
                   "/v1/gold-plan-approval-scope": "gold_plan_for_approval",
                   "/v1/compact-audit-offer": "compact_audit_offer", "/v1/compact-audit-take": "compact_audit_take",
                   "/v1/compact-audit-reply": "compact_audit_reply",
                   "/v1/early-audit-replica": "retain_early_replica",
                   "/v1/late-audit-challenge": "late_audit_challenge",
                   "/v1/compact-receipts-stage": "stage_compact_receipts",
                   "/v1/compact-receipts-collect": "collect_compact_receipts", "/v1/rosette-claims": "stage_rosette_claims",
                   "/v1/work-view": "work_view", "/v1/audit-activity": "audit_activity", "/v1/social": "social",
                   "/v1/ticket-atlas-scope": "ticket_atlas", "/v1/network-history": "network_history",
                   "/v1/audit-payment-votes": "audit_payment_votes",
                   "/v1/open-audit-work": "open_audit_work", "/v1/open-audit-open": "open_audit_open",
                   "/v1/open-audit-answer": "open_audit_answer",
                   "/v1/self-reservation-offer": "self_reservation_offer",
                   "/v1/self-reservation": "self_reservation",
                   "/v1/self-reservation-end": "self_reservation_end",
                   "/v1/status-next": "status"}
GET_OPERATIONS = {"/v1/status": "status", "/v1/ticket-atlas": "ticket_atlas",
                  "/v1/network-metrics": "network_metrics", "/v1/audit-backlog": "audit_backlog",
                  "/v1/work-peers": "work_peers", "/v1/network-index": "network_index"}
ROUTES = {**dict.fromkeys(GET_OPERATIONS, "GET"), **dict.fromkeys(POST_OPERATIONS, "POST")}
# When the application owns the work, its local miner takes and answers audits through
# these gateway methods instead (gold_gateway_server.owned_compact_audit_take/_reply).
OWNED_POST_OPERATIONS = {"/v1/compact-audit-take": "owned_compact_audit_take",
                         "/v1/compact-audit-reply": "owned_compact_audit_reply"}
# Answered only by a full node that serves Light Miners (gateway.light_door). Never offered to Work peers
# (native_work_transport.WORK_ROUTES): a Light Miner has its own messages, places and slots (light_frames).
LIGHT_DOOR_OPERATIONS = frozenset({"/v1/self-reservation-offer", "/v1/self-reservation", "/v1/self-reservation-end"})
# Answered only to the node's own miner, on the node's own listener.
LOCAL_OPERATIONS = frozenset({"/v1/owned-work-reserve", "/v1/owned-ticket-state"})
# Everything a full node answers to a Light Miner: what a stranger on the network reaches is decided here.
# The network history, the atlas of a range and the social pages are drawn by its Horizon. They only read the
# chain, or pass on an event its author signed. Left out on purpose: LOCAL_OPERATIONS and /v1/work-peers (the
# node's own miner), the replica, plan approval, payment vote and legacy routes.
LIGHT_MINER_ROUTES = frozenset({
    "/v1/status", "/v1/status-next", "/v1/network-metrics", "/v1/audit-backlog", "/v1/ticket-atlas",
    "/v1/self-reservation-offer", "/v1/self-reservation", "/v1/self-reservation-end",
    "/v1/planned-work", "/v1/planned-report", "/v1/planned-gold-work", "/v1/planned-gold-submit",
    "/v1/planned-gold-batch", "/v1/planned-gold-inclusion",
    "/v1/compact-receipts-collect", "/v1/compact-receipts-stage", "/v1/rosette-claims",
    "/v1/compact-audit-offer", "/v1/compact-audit-take", "/v1/compact-audit-reply",
    "/v1/open-audit-work", "/v1/open-audit-open", "/v1/open-audit-answer",
    "/v1/wallet-coin", "/v1/wallet-submit", "/v1/wallet-activity", "/v1/wallet-fee",
    "/v1/work-view", "/v1/audit-activity", "/v1/ticket-atlas-scope", "/v1/network-history", "/v1/social",
    "/v1/network-index"})
assert LIGHT_MINER_ROUTES <= ROUTES.keys() and LIGHT_DOOR_OPERATIONS <= LIGHT_MINER_ROUTES
# No request of this protocol nests deeper than a few levels. The parser's own limit depends on the
# Python version (3.14 reads thousands of levels), so the bound is stated here.
MAX_JSON_DEPTH = 32


def body_limit(gateway, path):
    """The longest request body of a route, in bytes: the same over HTTP and for a Light Miner's message."""
    extended = ("/v1/prepare-opening", "/v1/submit-opening", "/v1/planned-audit-message")
    limits = {item: MAX_OPENING_BODY_BYTES for item in extended}
    limits["/v1/planned-gold-submit"] = MAX_PROOF_HEX + MAX_BODY_BYTES
    if getattr(gateway, "archive_free_gold", False):
        limits["/v1/social"] = 2 * 24576 + MAX_BODY_BYTES
        limits["/v1/planned-gold-work"] = MAX_GOLD_CLAIM_HEX + MAX_BODY_BYTES
        limits["/v1/planned-gold-inclusion"] = MAX_GOLD_CLAIM_HEX + MAX_BODY_BYTES
        limits["/v1/planned-gold-submit"] += MAX_GOLD_CLAIM_HEX + 2 * MAX_GOLD_SCRIPT_BYTES
        limits["/v1/compact-receipts-stage"] = 2 * MAX_GOLD_SCRIPT_BYTES + MAX_BODY_BYTES
        limits["/v1/late-audit-challenge"] = 2 * MAX_BODY_BYTES
        limits["/v1/rosette-claims"] = 2 * MAX_GOLD_SCRIPT_BYTES + MAX_BODY_BYTES
    # Open audit dialogue (relay_open_audits): up to 8 retained reports, or one opening with its report.
    limits["/v1/open-audit-work"] = 8 * 1024 + MAX_BODY_BYTES
    limits["/v1/open-audit-open"] = 2 * MAX_BODY_BYTES
    if rules_for(getattr(gateway, "genesis", None)).autonomous_audits_from:
        limits["/v1/planned-report"] = 2 * _MAX_SCRIPT + MAX_BODY_BYTES  # the report carries its 100 witnesses
    if getattr(gateway, "archive_free_gold", False):  # and its near misses, bounded as on their own route
        limits["/v1/planned-report"] = limits.get("/v1/planned-report", MAX_BODY_BYTES) + 2 * MAX_GOLD_SCRIPT_BYTES
    return limits.get(path, MAX_BODY_BYTES)


def json_too_deep(raw):
    """True when the JSON text opens more than MAX_JSON_DEPTH arrays or objects inside one another."""
    if raw.count(b"[") + raw.count(b"{") <= MAX_JSON_DEPTH:
        return False
    depth, in_string, escaped = 0, False, False
    for byte in raw:
        if in_string:
            if escaped:
                escaped = False
            elif byte == 0x5C:
                escaped = True
            elif byte == 0x22:
                in_string = False
        elif byte == 0x22:
            in_string = True
        elif byte in (0x5B, 0x7B):
            depth += 1
            if depth > MAX_JSON_DEPTH:
                return True
        elif byte in (0x5D, 0x7D):
            depth -= 1
    return False


def _distinct_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("Duplicate JSON key")
        result[key] = value
    return result


def _reject_constant(_value):
    raise ValueError("Non-JSON number")


_refusals_logged = {}
_refusal_lock = threading.Lock()
_refusal_window = {"start": None, "written": 0, "held": 0}
_REFUSAL_LOG_SECONDS = 600
_REFUSAL_LOG_MEMORY = 64
_REFUSAL_LOG_LINES = 30


def _one_line(text, limit):
    return " ".join(str(text).split())[:limit]


def _log_refusal(operation, error):
    """Why a route was refused, in the gateway log: once per distinct reason every ten minutes, and at
    most 30 lines in ten minutes (then one line with how many were held back). Never raises: a
    diagnostic must not change the answer (the HTTP thread and the native work thread both call it)."""
    try:
        name = getattr(operation, "__name__", type(operation).__name__)
        reason = _one_line(error, 300)
        cause = error.__cause__
        if cause is not None:
            reason += " (%s: %s)" % (type(cause).__name__, _one_line(cause, 200))
        key = (name, type(error).__name__, reason)
        now = monotonic()
        held = 0
        with _refusal_lock:
            window = _refusal_window
            if window["start"] is None or now - window["start"] >= _REFUSAL_LOG_SECONDS:
                held = window["held"]
                window.update(start=now, written=0, held=0)
            if now - _refusals_logged.get(key, -_REFUSAL_LOG_SECONDS) < _REFUSAL_LOG_SECONDS:
                return
            if window["written"] >= _REFUSAL_LOG_LINES:
                window["held"] += 1
                return
            window["written"] += 1
            if len(_refusals_logged) >= _REFUSAL_LOG_MEMORY:
                _refusals_logged.pop(min(_refusals_logged, key=_refusals_logged.get))
            _refusals_logged[key] = now
        if held:
            logging.warning("Refused: %d other distinct refusals were not written in the last ten minutes", held)
        logging.warning("Refused %s: %s: %s", name, type(error).__name__, reason)
    except Exception:
        pass


# Network index (service_load): counts each refused route by its cause, and each answered one, here only (the one point
# HTTP, Light frames and native Work share), so a refusal is never also counted as served. Set by the full node's
# engine; None elsewhere.
refusal_counter = None
served_counter = None
# CoreObservationError names that are a cause of their own; every other one is "core_observation_unavailable".
_NAMED_REFUSALS = frozenset({"light_door_full", "issuer_work_window_unavailable", "identity_card_limit"})


def _count_refusal(cause):
    counter = refusal_counter
    if counter is not None:
        try:
            counter(cause)
        except Exception:
            pass  # counting never changes an answer


def _count_served():
    counter = served_counter
    if counter is not None:
        try:
            counter()
        except Exception:
            pass  # counting never changes an answer


_running = Counter()
_running_lock = threading.Lock()


def running_operations():
    """{operation: how many are being answered now}, for the gateway log (service_load)."""
    with _running_lock:
        return dict(+_running)


@contextmanager
def _counted(operation):
    name = getattr(operation, "__name__", type(operation).__name__)
    with _running_lock:
        _running[name] += 1
    try:
        yield
    finally:
        with _running_lock:
            _running[name] -= 1


def work_operation_result(operation, *args):
    try:
        with _counted(operation):
            result = operation(*args)
    except InvalidScope as refused:
        _log_refusal(operation, refused)
        status, error = HTTPStatus.BAD_REQUEST, "invalid_scope"
    except HeadChanged:
        status, error = HTTPStatus.CONFLICT, "head_changed"
    except RoundAlreadyAudited:
        status, error = HTTPStatus.CONFLICT, "round_already_audited"
    except ActorOrRoundNotAssigned:
        status, error = HTTPStatus.FORBIDDEN, "actor_or_round_not_assigned"
    except TicketPlanInactive:
        status, error = HTTPStatus.FORBIDDEN, "ticket_plan_inactive"
    except IdentityPlaceHeld as held:
        _count_refusal("identity_place_held")
        status, error = HTTPStatus.CONFLICT, held.args[0]
    except SelfReservationNotAdmitted as rejected:
        # Same answer as any Core refusal (503, try later): only the name changes, so the miner stops counting
        # this verdict as a refused connection (RF, Robert 10 Dec: "20 refused in 10 min").
        _log_refusal(operation, rejected)
        _count_refusal("self_reservation_not_admitted")
        status, error = HTTPStatus.SERVICE_UNAVAILABLE, "self_reservation_not_admitted"
    except CoreObservationError as rejected:
        if rejected.args == ("work_route_retired",):
            return HTTPStatus.GONE, {"schema": "PGN_LIGHT_ERROR_V1", "error": "work_route_retired", **rejected.retired_work_route}
        else:
            _log_refusal(operation, rejected)
            named = rejected.args[0] if len(rejected.args) == 1 and rejected.args[0] in _NAMED_REFUSALS else None
            _count_refusal(named or "core_observation_unavailable")
            status, error = HTTPStatus.SERVICE_UNAVAILABLE, "core_observation_unavailable"
    else:
        _count_served()
        return HTTPStatus.OK, result
    return status, {"schema": "PGN_LIGHT_ERROR_V1", "error": error}


def _accepts_gzip(header):
    for entry in header.lower().split(","):
        coding, separator, parameter = entry.strip().partition(";")
        if coding.strip() != "gzip":
            continue
        if not separator:
            return True
        name, _, value = parameter.strip().partition("=")
        if name.strip() != "q":
            continue
        try:
            return 0 < float(value) <= 1
        except ValueError:
            return False
    return False


class _Handler(BaseHTTPRequestHandler):
    def setup(self):
        self.request.settimeout(2.0)
        super().setup()

    def handle(self):
        """A listener that parks its idle connections (gold_gateway_server: persistent connections) answers one
        request per turn: the connection then waits for the next one outside the worker pool."""
        if not getattr(self.server, "parks", False):
            return super().handle()
        self.close_connection = True
        self.handle_one_request()

    def _keeps_open(self):
        """Keep this connection for the client's next request: its listener parks idle connections, the client did
        not ask to close, and the request was read to its end."""
        return (getattr(self.server, "parks", False) is True and getattr(self, "_body_consumed", True) is True
                and self.request_version in ("HTTP/1.0", "HTTP/1.1") and self.headers is not None
                and "close" not in self.headers.get("Connection", "").lower())

    def log_message(self, _format, *_args):
        # This harness emits no identities, request bodies, or transport logs.
        pass

    def _send_json(self, status, result, allow=None):
        body = json.dumps(result, ensure_ascii=True, separators=(",", ":"), allow_nan=False).encode("utf-8")
        work_view = status == HTTPStatus.OK and self.path == "/v1/work-view"
        compressed = (work_view and len(body) >= WORK_VIEW_COMPRESSION_MIN_BYTES
                      and _accepts_gzip(self.headers.get("Accept-Encoding", "")))
        if compressed:
            body = compress(body, compresslevel=1, mtime=0)
        keep = self._keeps_open()
        self.close_connection = not keep
        self.send_response_only(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "keep-alive" if keep else "close")
        if work_view:
            self.send_header("Vary", "Accept-Encoding")
        if compressed:
            self.send_header("Content-Encoding", "gzip")
        if allow is not None:
            self.send_header("Allow", allow)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def _error(self, status, error, allow=None):
        self._drain_unread_body()
        self._send_json(status, {"schema": "PGN_LIGHT_ERROR_V1", "error": error}, allow)

    def _drain_unread_body(self):
        """Read a small declared body that nobody read yet, before answering.

        A refusal sent before the body (unknown route, wrong method, a capability this node lacks, a bad Host)
        closed the connection with the request bytes still unread: Windows then resets it, and the client saw
        "connection aborted" (WinError 10053) instead of the refusal. A door's client takes that for a network
        fault, not for "this node is no door" (9 Dec 2026, test_light_door). Bounded: at most the largest body a
        route accepts, within the socket timeout already set; anything else is left as it was."""
        if getattr(self, "_body_consumed", True):
            return
        self._body_consumed = True
        try:
            lengths = self.headers.get_all("Content-Length", []) if self.headers is not None else []
            if len(lengths) != 1 or CONTENT_LENGTH.fullmatch(lengths[0]) is None or len(lengths[0]) > 7:
                return
            size = int(lengths[0])
            if 0 < size <= MAX_OPENING_BODY_BYTES:
                self.rfile.read(size)
        except Exception:
            pass

    def send_error(self, code, message=None, explain=None):
        self._error(code, "invalid_http_request")

    def _local_client(self):
        """The node's own miner: a loopback client of the node's own listener."""
        return self.client_address[0] == "127.0.0.1"

    def _route(self):
        self._body_consumed = False
        target = self.requestline.split()
        if len(target) != 3 or self.headers.defects:
            self._error(HTTPStatus.BAD_REQUEST, "invalid_http_request")
            return
        method, path, version = target
        if path not in ROUTES or path not in getattr(self.server, "public_routes", ROUTES):
            self._error(HTTPStatus.NOT_FOUND, "unknown_route")
            return
        if method != ROUTES[path]:
            self._error(HTTPStatus.METHOD_NOT_ALLOWED, "wrong_method", ROUTES[path])
            return
        if path in LOCAL_OPERATIONS and not self._local_client():
            self._error(HTTPStatus.NOT_FOUND, "capability_unavailable")
            return
        if path in LIGHT_DOOR_OPERATIONS and getattr(self.server.gateway, "light_door", None) is None:
            self._error(HTTPStatus.NOT_FOUND, "capability_unavailable")
            return
        expected_host = getattr(self.server, "expected_host", f"127.0.0.1:{self.server.server_port}")
        host = self.headers.get_all("Host", [])
        accepted_hosts = getattr(self.server, "accepted_hosts", (expected_host,))
        if version != "HTTP/1.1" or len(host) != 1 or host[0] not in accepted_hosts:
            self._error(HTTPStatus.BAD_REQUEST, "invalid_loopback_request")
            return
        if self.headers.get_all("Transfer-Encoding") is not None:
            self._error(HTTPStatus.BAD_REQUEST, "unsupported_transfer_encoding")
            return
        if self.headers.get_all("Expect") is not None:
            self._error(HTTPStatus.EXPECTATION_FAILED, "unsupported_expectation")
            return
        lengths = self.headers.get_all("Content-Length", [])
        if method == "GET" and not lengths:
            self._get(path)
            return
        raw = self._read_body(lengths, body_limit(self.server.gateway, path))
        if raw is None:
            return
        if method == "POST":
            self._post(path, raw)
        elif raw:
            self._error(HTTPStatus.BAD_REQUEST, "unexpected_body")
        else:
            self._get(path)

    def _get(self, path):
        if path == "/v1/work-peers" and not self._local_client():
            self._error(HTTPStatus.NOT_FOUND, "capability_unavailable")
            return
        operation = getattr(self.server.gateway, GET_OPERATIONS[path], None)
        if operation is None:
            self._error(HTTPStatus.NOT_FOUND, "capability_unavailable")
        else:
            self._invoke(operation)

    def _read_body(self, lengths, limit):
        if not lengths:
            self._error(HTTPStatus.LENGTH_REQUIRED, "content_length_required")
            return None
        if len(lengths) != 1 or CONTENT_LENGTH.fullmatch(lengths[0]) is None:
            self._error(HTTPStatus.BAD_REQUEST, "invalid_content_length")
            return None
        size = lengths[0]
        if len(size) > len(str(limit)) or int(size) > limit:
            self._error(HTTPStatus.REQUEST_ENTITY_TOO_LARGE, "body_too_large")
            return None
        size = int(size)
        self._body_consumed = True
        try:
            # For a bounded request, consuming the declared bytes before a
            # rejection keeps Windows from aborting an unread TCP connection.
            raw = self.rfile.read(size)
        except TimeoutError:
            self._error(HTTPStatus.REQUEST_TIMEOUT, "incomplete_body")
            return None
        if len(raw) != size:
            self._error(HTTPStatus.BAD_REQUEST, "incomplete_body")
            return None
        return raw

    def _post(self, path, raw):
        types = self.headers.get_all("Content-Type", [])
        if len(types) != 1 or JSON_TYPE.fullmatch(types[0].strip()) is None:
            self._error(HTTPStatus.UNSUPPORTED_MEDIA_TYPE, "json_required")
            return
        try:
            if json_too_deep(raw):
                raise ValueError("JSON nested too deep")
            payload = json.loads(raw.decode("utf-8"), object_pairs_hook=_distinct_object,
                                 parse_constant=_reject_constant)
        except (ValueError, RecursionError):
            self._error(HTTPStatus.BAD_REQUEST, "invalid_json")
            return
        if path == "/v1/status-next":
            self._status_next(payload)
            return
        operation = getattr(self.server.gateway, POST_OPERATIONS[path], None)
        if (self._local_client() and getattr(self.server.gateway, "application_owned_work", False)
                and path in OWNED_POST_OPERATIONS):
            operation = getattr(self.server.gateway, OWNED_POST_OPERATIONS[path], operation)
        if operation is None:
            self._error(HTTPStatus.NOT_FOUND, "capability_unavailable")
            return
        self._invoke(operation, payload)

    def _status_next(self, payload):
        """The node's status once its head is no longer `after` (server push by long polling, as Stratum pushes new
        work): answered at once when the head already moved, else held outside the worker pool (gold_gateway_server
        _HeadRoom) and answered when the node's Core wakes it on a new block, or after HEAD_HOLD_SECONDS."""
        room = getattr(self.server, "head_room", None)
        if room is None:
            self._error(HTTPStatus.NOT_FOUND, "capability_unavailable")
            return
        after = payload.get("after") if type(payload) is dict and len(payload) == 1 else None
        if type(after) is not str or len(after) != 64:
            self._error(HTTPStatus.BAD_REQUEST, "invalid_scope")
            return
        status, result = self.server.head_status()
        if (status == HTTPStatus.OK and result.get("head_hash") == after and self._keeps_open()
                and self.server.hold_until_head(self.request, self.client_address)):
            self.close_connection, self._held = False, True
            return
        self._send_json(status, result)

    def _invoke(self, operation, *args):
        status, result = work_operation_result(operation, *args)
        self._send_json(status, result)

    do_GET = do_POST = do_HEAD = do_OPTIONS = _route


class LoopbackHttpHarness(HTTPServer):
    """Construction binds only a transient IPv4 localhost port. There is no CLI."""

    def __init__(self, gateway):
        self.gateway = gateway
        super().__init__(("127.0.0.1", 0), _Handler)
