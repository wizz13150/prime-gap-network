"""A refused audit exchange says why: the gateway logs the reason, the miner's status line carries it."""
import os
import sys
import unittest

SOURCE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path[:0] = [os.path.join(SOURCE, "src", "engine", "gold"), os.path.join(SOURCE, "src", "engine", "runtime_host"),
                os.path.join(SOURCE, "src", "protocol")]

import loopback_http  # noqa: E402
from compact_audit_worker import error_detail  # noqa: E402
from light_gateway import CoreObservationError, InvalidScope  # noqa: E402
from light_work_client import WorkConnectionError  # noqa: E402


class GatewayLogsRefusals(unittest.TestCase):
    def setUp(self):
        loopback_http._refusals_logged.clear()

    def test_invalid_scope_is_logged_once_with_its_cause(self):
        def open_audit_open(payload):
            try:
                raise ValueError("bad beacon")
            except ValueError as error:
                raise InvalidScope("The opening differs from this branch's claim and beacon") from error

        with self.assertLogs(level="WARNING") as logs:
            for _ in range(3):
                status, body = loopback_http.work_operation_result(open_audit_open, {})
        self.assertEqual(status, loopback_http.HTTPStatus.BAD_REQUEST)
        self.assertEqual(body["error"], "invalid_scope")
        self.assertEqual(len(logs.output), 1)
        self.assertIn("open_audit_open", logs.output[0])
        self.assertIn("claim and beacon", logs.output[0])
        self.assertIn("ValueError: bad beacon", logs.output[0])

    def test_core_unavailable_is_logged(self):
        def open_audit_open(payload):
            raise CoreObservationError("Core could not check the opening")

        with self.assertLogs(level="WARNING") as logs:
            status, body = loopback_http.work_operation_result(open_audit_open, {})
        self.assertEqual(body["error"], "core_observation_unavailable")
        self.assertIn("Core could not check the opening", logs.output[0])

    def test_success_logs_nothing(self):
        status, body = loopback_http.work_operation_result(lambda payload: {"ok": True}, {})
        self.assertEqual((status, body), (loopback_http.HTTPStatus.OK, {"ok": True}))
        self.assertEqual(loopback_http._refusals_logged, {})

    def test_memory_is_bounded(self):
        for index in range(loopback_http._REFUSAL_LOG_MEMORY + 10):
            def route(payload, index=index):
                raise InvalidScope("reason %d" % index)
            with self.assertLogs(level="WARNING"):
                loopback_http.work_operation_result(route, {})
        self.assertLessEqual(len(loopback_http._refusals_logged), loopback_http._REFUSAL_LOG_MEMORY)


class MinerDetail(unittest.TestCase):
    def test_refused_exchange_names_route_and_status(self):
        error = WorkConnectionError("Open audit refused: invalid_scope").at(("127.0.0.1", 1, None),
                                                                           "/v1/open-audit-open", 400)
        detail = error_detail(error)
        self.assertEqual(detail["error"], "WorkConnectionError")
        self.assertEqual(detail["route"], "/v1/open-audit-open")
        self.assertEqual(detail["http_status"], 400)
        self.assertIn("invalid_scope", detail["text"])

    def test_plain_error_is_short(self):
        detail = error_detail(ValueError("x" * 1000))
        self.assertEqual(detail["error"], "ValueError")
        self.assertEqual(len(detail["text"]), 240)


if __name__ == "__main__":
    unittest.main()
