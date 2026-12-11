"""The miner times every exchange with a full node and says when one was refused or cut off.

Horizon shows it next to the mode switch. Any full node is measured the same way.
Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_gateway_exchange_timing.py
"""
from contextlib import redirect_stdout
import io
import json
import os
from pathlib import Path
import sys
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]
for extra in os.environ.get("PGN_GOLD_EXTRA", "").split(os.pathsep):
    if extra:
        sys.path.append(extra)

import desktop_light_worker as worker  # noqa: E402
import light_work_client as client  # noqa: E402

GENESIS = client.PRIVATE_FRESH_GOLD_GENESIS
PIN = "1" * 64


class Reply:
    def __init__(self, status, body=b""):
        self.status = status
        self.body = body
        self.length = len(body)

    def __enter__(self):
        return self

    def __exit__(self, *ignored):
        return False

    def getheader(self, name):
        return "application/json" if name == "Content-Type" else None

    def read(self, limit):
        return self.body[:limit]


class Connection:
    """One scripted answer per connection; nothing leaves this computer."""

    answer = None

    def __init__(self, host, port, timeout, context):
        self.host, self.port = host, port
        self.sock = mock.Mock()
        self.sock.getpeercert.return_value = b"certificate"

    def connect(self):
        if isinstance(Connection.answer, BaseException):
            raise Connection.answer

    def request(self, *ignored, **named):
        pass

    def getresponse(self):
        if callable(Connection.answer):
            return Connection.answer()
        return Connection.answer

    def close(self):
        pass


def status_body():
    return json.dumps({"schema": "PGN_LIGHT_STATUS_V1", "genesis": GENESIS, "head_hash": "a" * 64,
                       "head_height": 7, "ready": True}).encode()


class ExchangeTiming(unittest.TestCase):
    def setUp(self):
        self.seen = []
        for target, value in (("HTTPSConnection", Connection), ("certificate_key_pin", lambda certificate: PIN)):
            patched = mock.patch.object(client, target, value)
            patched.start()
            self.addCleanup(patched.stop)
        self.client = client.LightWorkClient("https://node.example:8443", GENESIS, PIN,
                                             observe_exchange=lambda *exchange, route=None: self.seen.append(exchange + (route,)))

    def exchange(self):
        return self.client._exchange_at(self.client.preferred_gateway, "GET", "/v1/status", "PGN_LIGHT_STATUS_V1", None)

    def test_an_answer_is_timed(self):
        Connection.answer = Reply(200, status_body())
        self.assertTrue(self.exchange()["ready"])
        self.assertEqual(len(self.seen), 1)
        host, port, seconds, refused, route = self.seen[0]
        self.assertEqual(route, "/v1/status")
        self.assertEqual((host, port, refused), ("node.example", 8443, False))
        self.assertGreaterEqual(seconds, 0.0)
        self.assertLess(seconds, 5.0)

    def test_a_busy_node_refuses(self):
        for code in (429, 502, 503, 504):
            Connection.answer = Reply(code)
            with self.assertRaises(client.WorkServiceUnavailable):
                self.exchange()
        self.assertEqual([exchange[3] for exchange in self.seen], [True] * 4)

    def test_a_cut_connection_is_refused(self):
        Connection.answer = ConnectionResetError("the node closed the connection")
        with self.assertRaises(client.WorkServiceUnavailable):
            self.exchange()

        def cut():
            raise client.IncompleteRead(b"")
        Connection.answer = cut
        with self.assertRaises(client.WorkServiceUnavailable):
            self.exchange()
        Connection.answer = Reply(200, status_body())
        Connection.answer.length += 10  # The answer stops before its announced end.
        with self.assertRaises(client.WorkServiceUnavailable):
            self.exchange()
        self.assertEqual([exchange[3] for exchange in self.seen], [True] * 3)

    def test_a_self_reservation_verdict_is_an_answer(self):
        # RF (Robert, 10 Dec): after a Gold, Core refuses the range it closed; still retried (503), never a refusal.
        verdict = json.dumps({"schema": "PGN_LIGHT_ERROR_V1", "error": "self_reservation_not_admitted"}).encode()
        for route in ("/v1/planned-report", "/v1/planned-work"):
            Connection.answer = Reply(503, verdict)
            with self.assertRaises(client._RetryableWorkResponse) as retried:  # Retried exactly as before.
                self.client._exchange_at(self.client.preferred_gateway, "POST", route, "PGN_LIGHT_PLANNED_WORK_V1", {})
            self.assertEqual(str(retried.exception), "Work service returned HTTP 503")
        Connection.answer = Reply(503, verdict)
        with self.assertRaises(client.WorkServiceUnavailable):
            self.exchange()  # Another route: a plain refusal.
        Connection.answer = Reply(503, json.dumps({"schema": "PGN_LIGHT_ERROR_V1", "error": "core_observation_unavailable"}).encode())
        with self.assertRaises(client.WorkServiceUnavailable):
            self.client._exchange_at(self.client.preferred_gateway, "POST", "/v1/planned-report", "PGN_LIGHT_PLANNED_WORK_V1", {})
        self.assertEqual([exchange[3] for exchange in self.seen], [False, False, True, True])

    def test_a_protocol_answer_is_an_answer(self):
        # "The head changed" is the node answering, not refusing.
        Connection.answer = Reply(409)
        with self.assertRaises(client.WorkHeadChanged):
            self.exchange()
        self.assertEqual(self.seen[0][3], False)

    def test_a_broken_observer_never_stops_the_exchange(self):
        def broken(*ignored):
            raise RuntimeError("display gone")
        self.client._observe_exchange = broken
        Connection.answer = Reply(200, status_body())
        self.assertTrue(self.exchange()["ready"])

    def test_without_an_observer_nothing_changes(self):
        quiet = client.LightWorkClient("https://node.example:8443", GENESIS, PIN)
        Connection.answer = Reply(200, status_body())
        self.assertTrue(quiet._exchange_at(quiet.preferred_gateway, "GET", "/v1/status", "PGN_LIGHT_STATUS_V1", None)["ready"])


class WorkerPacket(unittest.TestCase):
    def test_the_miner_tells_horizon_in_one_line(self):
        output = io.StringIO()
        with redirect_stdout(output):
            worker.report_gateway_exchange("node.example", 8443, 0.31249, False)
        lines = output.getvalue().splitlines()
        self.assertEqual(len(lines), 1)
        packet = json.loads(lines[0])
        self.assertEqual(packet["schema"], "PGN_LIGHT_WORKER_V1")
        self.assertEqual(packet["message"], "")
        self.assertEqual(packet["gateway_exchange"],
                         {"host": "node.example", "port": 8443, "seconds": 0.312, "refused": False})

    def test_the_log_names_the_route_that_repeats(self):
        output = io.StringIO()
        with redirect_stdout(output):
            worker.report_gateway_exchange("node.example", 8443, 0.05, False, route="/v1/planned-audit-state")
            worker.report_gateway_exchange("node.example", 8443, 0.05, False, route="not a route")
        first, second = (json.loads(line)["gateway_exchange"] for line in output.getvalue().splitlines())
        self.assertEqual(first["route"], "/v1/planned-audit-state")
        self.assertNotIn("route", second)


if __name__ == "__main__":
    unittest.main()
