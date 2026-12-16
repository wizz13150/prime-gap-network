"""R31. Consecutive requests on an in-memory stream. Production sends Connection: close."""
from io import BytesIO
import json
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

import loopback_http as http
from horizon_core_rpc import CoreRpcError
from light_gateway import LightGateway


class RefusedThenReady(unittest.TestCase):
    def setUp(self):
        self.enterContext(patch.object(http, "_refusals_logged", {}))
        self.enterContext(patch.object(http, "_refusal_window", dict(start=None, written=0, held=0)))
        self.node = object.__new__(LightGateway)
        self.node.rpc = SimpleNamespace(call=Mock(side_effect=CoreRpcError(-25, "unqualified old report")))
        self.node.planned_report = lambda payload: self.node._call("pgnpreviewticketlane", [])
        self.ready = {"ready": True, "head_hash": "ad"*32}
        self.node.status = Mock(return_value=self.ready)
        self.data = b'{"proof":"local-body-marker"}'
        self.handler = object.__new__(http._Handler)
        self.handler.server = SimpleNamespace(gateway=self.node, server_port=0, expected_host="offline.invalid")
        self.handler.client_address = ("127.0.0.1", 0)

    def send(self, route, expected_status, expected_error):
        first = (b"POST " + route + b" HTTP/1.1\r\nHost: offline.invalid\r\nContent-Type: application/json\r\n"
                 + f"Content-Length: {len(self.data)}\r\n\r\n".encode() + self.data)
        second = b"GET /v1/status HTTP/1.1\r\nHost: offline.invalid\r\n\r\n"
        h = self.handler
        h.rfile = BytesIO(first + second)
        for offset, status, result in (
                (len(first), expected_status, {"schema": "PGN_LIGHT_ERROR_V1", "error": expected_error}),
                (len(first) + len(second), 200, self.ready)):
            h.wfile = BytesIO()
            # Drive the two parser invocations explicitly. No socket or implicit keep-alive.
            h.handle_one_request()
            self.assertEqual(h.rfile.tell(), offset)
            self.assertTrue(h.close_connection)
            header, raw = h.wfile.getvalue().split(b"\r\n\r\n", 1)
            self.assertEqual(int(header.split()[1]), status)
            self.assertIn(b"Connection: close", header)
            self.assertIn(f"Content-Length: {len(raw)}".encode(), header)
            self.assertEqual(json.loads(raw), result)
            for hidden in (b"local-body-marker", b"unqualified old report", b"local-folder"):
                self.assertNotIn(hidden, h.wfile.getvalue())
        self.node.status.assert_called_once_with()

    def test_refusal_before_reading_the_body_leaves_the_following_request_intact(self):
        self.send(b"/v1/self-reservation", 404, "capability_unavailable")
        self.node.rpc.call.assert_not_called()

    def test_refusal_after_reading_the_body_even_if_logging_fails(self):
        with patch.object(http.logging, "warning", side_effect=OSError("local-folder/log unavailable")) as warning:
            self.send(b"/v1/planned-report", 503, "core_observation_unavailable")
        warning.assert_called_once()
        self.assertIn("unqualified old report", str(warning.call_args))
        self.node.rpc.call.assert_called_once_with("pgnpreviewticketlane", [])
