"""The loopback gateway's HTTP reader refuses every malformed or ambiguous request.

loopback_http.py is the only HTTP parser between the light miner and the gateway.
These tests open a real socket to it, send raw requests byte by byte as a client
would, and check each refusal: the status, the error name, and that the gateway
method was never reached. They also check the answers that must succeed, the
mapping of gateway exceptions to statuses, and the gzip rule of the work view.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_loopback_http_parser.py
"""
import gzip
import json
import os
from pathlib import Path
import socket
import sys
import threading
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from light_gateway import (ActorOrRoundNotAssigned, CoreObservationError, HeadChanged,  # noqa: E402
                           InvalidScope, RoundAlreadyAudited, TicketPlanInactive)
import loopback_http  # noqa: E402
from loopback_http import LoopbackHttpHarness, MAX_BODY_BYTES, _accepts_gzip  # noqa: E402


class FakeGateway:
    """Records every call; each method answers what the test put in `answers`."""

    def __init__(self):
        self.calls = []
        self.answers = {}
        self.application_owned_work = False

    def _answer(self, name, *args):
        self.calls.append((name, args))
        answer = self.answers.get(name, {"ok": name})
        if isinstance(answer, BaseException):
            raise answer
        return answer

    def status(self):
        return self._answer("status")

    def prepare(self, payload):
        return self._answer("prepare", payload)

    def work_view(self, payload):
        return self._answer("work_view", payload)

    def compact_audit_take(self, payload):
        return self._answer("compact_audit_take", payload)

    def owned_compact_audit_take(self, payload):
        return self._answer("owned_compact_audit_take", payload)


class Server:
    def __init__(self):
        self.gateway = FakeGateway()
        self.httpd = LoopbackHttpHarness(self.gateway)
        self.port = self.httpd.server_port
        self.host = f"127.0.0.1:{self.port}"
        self.thread = threading.Thread(target=self.httpd.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
        self.thread.start()

    def close(self):
        self.httpd.shutdown()
        self.httpd.server_close()
        self.thread.join(5)


def raw_exchange(port, raw, timeout=10):
    """Send raw bytes and read until the server closes."""
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as connection:
        connection.sendall(raw)
        chunks = []
        while True:
            chunk = connection.recv(65536)
            if not chunk:
                break
            chunks.append(chunk)
    return b"".join(chunks)


def exchange(port, raw, timeout=10):
    """Send raw bytes, read until the server closes, and split the answer."""
    head, _, body = raw_exchange(port, raw, timeout).partition(b"\r\n\r\n")
    lines = head.decode("latin-1").split("\r\n")
    status = int(lines[0].split()[1])
    headers = {}
    for line in lines[1:]:
        name, _, value = line.partition(":")
        headers.setdefault(name.strip().lower(), []).append(value.strip())
    return status, headers, body


def request(method, path, host, body=None, headers=(), length=None, version="HTTP/1.1"):
    lines = [f"{method} {path} {version}"]
    if host is not None:
        lines.append(f"Host: {host}")
    lines.extend(headers)
    if body is not None:
        lines.append(f"Content-Length: {len(body) if length is None else length}")
    raw = ("\r\n".join(lines) + "\r\n\r\n").encode("latin-1")
    return raw + (body or b"")


def post(host, path, payload, headers=("Content-Type: application/json",)):
    body = payload if isinstance(payload, bytes) else json.dumps(payload).encode()
    return request("POST", path, host, body, headers)


class LoopbackParser(unittest.TestCase):
    def setUp(self):
        self.server = Server()
        self.addCleanup(self.server.close)
        self.gateway = self.server.gateway
        self.host = self.server.host

    def send(self, raw):
        status, headers, body = exchange(self.server.port, raw)
        return status, headers, body

    def assertRefused(self, raw, status, error):
        got, headers, body = self.send(raw)
        self.assertEqual(got, status, body)
        self.assertEqual(json.loads(body), {"schema": "PGN_LIGHT_ERROR_V1", "error": error})
        self.assertEqual(self.gateway.calls, [], "a refused request reached the gateway")
        return headers

    # What must succeed.

    def test_a_report_with_its_witnesses_fits_only_where_audits_need_no_miner(self):
        from autonomous_deposit import _MAX_SCRIPT
        from dataclasses import replace
        from unittest.mock import patch
        from gold_chain_rules import WEEKLY_AUDIT_RULES
        self.gateway.planned_report = lambda payload: self.gateway._answer("planned_report", payload)
        payload = {"deposit": "ab" * _MAX_SCRIPT}
        self.assertEqual(self.send(post(self.host, "/v1/planned-report", payload))[0], 413)
        self.assertEqual(self.gateway.calls, [])
        with patch.object(loopback_http, "rules_for", lambda _: replace(WEEKLY_AUDIT_RULES, autonomous_audits_from=1)):
            self.assertEqual(self.send(post(self.host, "/v1/planned-report", payload))[0], 200)
            self.assertEqual(self.gateway.calls, [("planned_report", (payload,))])
            self.assertEqual(self.send(post(self.host, "/v1/planned-work", payload))[0], 413)

    def test_status_answers(self):
        status, headers, body = self.send(request("GET", "/v1/status", self.host))
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(body), {"ok": "status"})
        self.assertEqual(headers["content-type"], ["application/json; charset=utf-8"])
        self.assertEqual(headers["cache-control"], ["no-store"])
        self.assertEqual(headers["connection"], ["close"])
        self.assertEqual(headers["content-length"], [str(len(body))])

    def test_get_with_an_empty_body_answers(self):
        status, _, _ = self.send(request("GET", "/v1/status", self.host, b""))
        self.assertEqual(status, 200)

    def test_post_passes_the_parsed_payload(self):
        status, _, body = self.send(post(self.host, "/v1/prepare", {"a": [1, 2], "b": "x"}))
        self.assertEqual(status, 200)
        self.assertEqual(self.gateway.calls, [("prepare", ({"a": [1, 2], "b": "x"},))])

    def test_json_type_with_utf8_charset_is_accepted(self):
        for value in ("application/json; charset=utf-8", 'application/json;charset="UTF-8"', "APPLICATION/JSON"):
            with self.subTest(value=value):
                status, _, _ = self.send(post(self.host, "/v1/prepare", {}, (f"Content-Type: {value}",)))
                self.assertEqual(status, 200)

    def test_owned_work_sends_the_local_audit_take_to_the_owned_method(self):
        self.gateway.application_owned_work = True
        self.send(post(self.host, "/v1/compact-audit-take", {}))
        self.gateway.application_owned_work = False
        self.send(post(self.host, "/v1/compact-audit-take", {}))
        self.assertEqual([name for name, _ in self.gateway.calls], ["owned_compact_audit_take", "compact_audit_take"])

    # The request line and the host.

    def test_unknown_route(self):
        self.assertRefused(request("GET", "/v1/nothing", self.host), 404, "unknown_route")
        self.assertRefused(request("GET", "/v1/status?x=1", self.host), 404, "unknown_route")

    def test_wrong_method_names_the_right_one(self):
        headers = self.assertRefused(request("POST", "/v1/status", self.host, b""), 405, "wrong_method")
        self.assertEqual(headers["allow"], ["GET"])
        headers = self.assertRefused(request("GET", "/v1/prepare", self.host), 405, "wrong_method")
        self.assertEqual(headers["allow"], ["POST"])

    def test_head_gets_no_body(self):
        status, headers, body = self.send(request("HEAD", "/v1/status", self.host))
        self.assertEqual(status, 405)
        self.assertEqual(body, b"")
        self.assertNotEqual(headers["content-length"], ["0"])
        self.assertEqual(self.gateway.calls, [])

    def test_only_http_1_1(self):
        self.assertRefused(request("GET", "/v1/status", self.host, version="HTTP/1.0"), 400, "invalid_loopback_request")

    def test_host_must_be_exactly_the_loopback_port(self):
        for host in (None, "localhost:%d" % self.server.port, "127.0.0.1", "127.0.0.1:1", "evil.example"):
            with self.subTest(host=host):
                self.assertRefused(request("GET", "/v1/status", host), 400, "invalid_loopback_request")

    def test_two_host_headers(self):
        raw = request("GET", "/v1/status", self.host, headers=(f"Host: {self.host}",))
        self.assertRefused(raw, 400, "invalid_loopback_request")

    def test_accepted_hosts_can_be_widened_by_the_server(self):
        self.server.httpd.accepted_hosts = (self.host, "wizz:8443")
        status, _, _ = self.send(request("GET", "/v1/status", "wizz:8443"))
        self.assertEqual(status, 200)

    def test_malformed_request_line(self):
        # Python's reader treats these as HTTP/0.9, so the refusal has no status line: only the body.
        for line in (b"GET /v1/status", b"GET /v1/status HTTP/1.1 extra", b"GET /v1/status HTTP/x", b"POST /v1/prepare"):
            with self.subTest(line=line):
                answer = raw_exchange(self.server.port, line + b"\r\nHost: " + self.host.encode() + b"\r\n\r\n")
                self.assertIn(b'"error":"invalid_http_request"', answer)
                self.assertEqual(self.gateway.calls, [])

    # Framing: the reader never guesses where a body ends.

    def test_transfer_encoding_is_refused(self):
        raw = request("POST", "/v1/prepare", self.host,
                      headers=("Content-Type: application/json", "Transfer-Encoding: chunked"))
        self.assertRefused(raw, 400, "unsupported_transfer_encoding")

    def test_transfer_encoding_beside_a_length_is_refused(self):
        raw = request("POST", "/v1/prepare", self.host, b"", length="2",
                      headers=("Content-Type: application/json", "Transfer-Encoding: identity"))
        self.assertRefused(raw, 400, "unsupported_transfer_encoding")

    def test_expect_is_refused(self):
        raw = request("POST", "/v1/prepare", self.host, b"", length="2",
                      headers=("Content-Type: application/json", "Expect: 100-continue"))
        self.assertRefused(raw, 417, "unsupported_expectation")

    def test_post_needs_a_length(self):
        raw = request("POST", "/v1/prepare", self.host, headers=("Content-Type: application/json",))
        self.assertRefused(raw, 411, "content_length_required")

    def test_ambiguous_lengths_are_refused(self):
        for value in ("+2", "02", " 2x", "2, 2", "-2", "0x2", "2.0", ""):
            with self.subTest(value=value):
                raw = request("POST", "/v1/prepare", self.host, b"",
                              headers=("Content-Type: application/json",), length=value)
                self.assertRefused(raw, 400, "invalid_content_length")

    def test_two_lengths_are_refused_even_when_equal(self):
        raw = request("POST", "/v1/prepare", self.host, b"", length="2",
                      headers=("Content-Type: application/json", "Content-Length: 2"))
        self.assertRefused(raw, 400, "invalid_content_length")

    def test_bodies_over_the_limit_are_refused_before_reading(self):
        for value in (str(MAX_BODY_BYTES + 1), "9" * 40):
            with self.subTest(value=value):
                raw = request("POST", "/v1/prepare", self.host, b"",
                              headers=("Content-Type: application/json",), length=value)
                self.assertRefused(raw, 413, "body_too_large")

    def test_a_body_at_the_limit_is_read(self):
        body = json.dumps({"pad": "x" * (MAX_BODY_BYTES - 11)}).encode()
        self.assertEqual(len(body), MAX_BODY_BYTES)
        status, _, _ = self.send(post(self.host, "/v1/prepare", body))
        self.assertEqual(status, 200)

    def test_a_short_body_times_out(self):
        raw = request("POST", "/v1/prepare", self.host, b"{}",
                      headers=("Content-Type: application/json",), length="10")
        self.assertRefused(raw, 408, "incomplete_body")

    def test_a_get_with_a_body_is_refused(self):
        self.assertRefused(request("GET", "/v1/status", self.host, b"{}"), 400, "unexpected_body")

    # The JSON body.

    def test_post_needs_json(self):
        for headers in ((), ("Content-Type: text/plain",), ("Content-Type: application/json; charset=latin-1",),
                        ("Content-Type: application/jsonx",),
                        ("Content-Type: application/json", "Content-Type: application/json")):
            with self.subTest(headers=headers):
                self.assertRefused(post(self.host, "/v1/prepare", {}, headers), 415, "json_required")

    def test_invalid_json_is_refused(self):
        bodies = (b"{", b'{"a":1,"a":2}', b'{"a":NaN}', b'{"a":Infinity}', b'{"a":-Infinity}',
                  b"\xff\xfe{}", b"{} {}", b"[" * (MAX_BODY_BYTES // 2) + b"]" * (MAX_BODY_BYTES // 2))
        for body in bodies:
            with self.subTest(body=body[:20]):
                self.assertRefused(post(self.host, "/v1/prepare", body), 400, "invalid_json")

    def test_duplicate_keys_are_refused_at_any_depth(self):
        self.assertRefused(post(self.host, "/v1/prepare", b'{"a":[{"b":1,"b":1}]}'), 400, "invalid_json")

    # The gateway's answers.

    def test_missing_capability(self):
        self.assertRefused(request("GET", "/v1/network-metrics", self.host), 404, "capability_unavailable")
        self.assertRefused(post(self.host, "/v1/reconcile", {}), 404, "capability_unavailable")

    def test_gateway_exceptions_map_to_statuses(self):
        cases = ((InvalidScope("x"), 400, "invalid_scope"), (HeadChanged("x"), 409, "head_changed"),
                 (RoundAlreadyAudited("x"), 409, "round_already_audited"),
                 (ActorOrRoundNotAssigned("x"), 403, "actor_or_round_not_assigned"),
                 (TicketPlanInactive("x"), 403, "ticket_plan_inactive"),
                 (CoreObservationError("x"), 503, "core_observation_unavailable"))
        for exception, status, error in cases:
            with self.subTest(error=error):
                self.gateway.answers["prepare"] = exception
                got, _, body = self.send(post(self.host, "/v1/prepare", {}))
                self.assertEqual(got, status)
                self.assertEqual(json.loads(body), {"schema": "PGN_LIGHT_ERROR_V1", "error": error})

    def test_a_retired_route_is_gone_with_its_scope(self):
        retired = CoreObservationError("work_route_retired")
        retired.retired_work_route = {"head_hash": "ab" * 32, "work_epoch": 7}
        self.gateway.answers["prepare"] = retired
        status, _, body = self.send(post(self.host, "/v1/prepare", {}))
        self.assertEqual(status, 410)
        self.assertEqual(json.loads(body), {"schema": "PGN_LIGHT_ERROR_V1", "error": "work_route_retired",
                                            "head_hash": "ab" * 32, "work_epoch": 7})

    # The work view's compression.

    def test_a_large_work_view_is_gzipped_only_when_asked(self):
        view = {"rows": ["x" * 100] * 200}
        self.gateway.answers["work_view"] = view
        status, headers, body = self.send(post(self.host, "/v1/work-view", {},
                                               ("Content-Type: application/json", "Accept-Encoding: br, gzip")))
        self.assertEqual(status, 200)
        self.assertEqual(headers["content-encoding"], ["gzip"])
        self.assertEqual(headers["vary"], ["Accept-Encoding"])
        self.assertEqual(json.loads(gzip.decompress(body)), view)
        status, headers, body = self.send(post(self.host, "/v1/work-view", {},
                                               ("Content-Type: application/json", "Accept-Encoding: gzip;q=0")))
        self.assertNotIn("content-encoding", headers)
        self.assertEqual(json.loads(body), view)

    def test_a_small_work_view_is_never_gzipped(self):
        status, headers, _ = self.send(post(self.host, "/v1/work-view", {},
                                            ("Content-Type: application/json", "Accept-Encoding: gzip")))
        self.assertEqual(status, 200)
        self.assertNotIn("content-encoding", headers)
        self.assertEqual(headers["vary"], ["Accept-Encoding"])

    def test_one_bad_request_does_not_stop_the_server(self):
        raw_exchange(self.server.port, b"\x00\xff garbage\r\n\r\n")
        status, _, _ = self.send(request("GET", "/v1/status", self.host))
        self.assertEqual(status, 200)


class AcceptsGzip(unittest.TestCase):
    def test_values(self):
        cases = {"gzip": True, "GZIP": True, " br , gzip ": True, "gzip;q=1": True, "gzip; q=0.5": True,
                 "gzip;q=0.001": True, "gzip;q=0": False, "gzip;q=0.0": False, "gzip;q=1.5": False,
                 "gzip;q=abc": False, "gzip;q=-1": False, "identity": False, "": False, "x-gzip": False,
                 "*": False, "deflate, br": False}
        for header, expected in cases.items():
            with self.subTest(header=header):
                self.assertIs(_accepts_gzip(header), expected)


class Routes(unittest.TestCase):
    def test_get_and_post_routes_do_not_overlap(self):
        self.assertFalse(set(loopback_http.GET_OPERATIONS) & set(loopback_http.POST_OPERATIONS))

    def test_every_route_is_a_v1_path(self):
        for path in loopback_http.ROUTES:
            with self.subTest(path=path):
                self.assertRegex(path, r"^/v1/[a-z0-9-]+$")


if __name__ == "__main__":
    unittest.main(verbosity=1)
