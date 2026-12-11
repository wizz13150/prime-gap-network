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
        loopback_http._refusal_window.update(start=None, written=0, held=0)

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

    def test_self_reservation_verdict_keeps_503_with_its_name(self):
        # RF: Core's "Self reservation rejected" is still "try later" (503), named so the miner stops counting it
        # as a refused connection; it is still logged.
        import light_gateway

        class Rpc:
            def call(self, method, args=None):
                raise light_gateway.CoreRpcError(-25, "Self reservation rejected")

        gateway = light_gateway.LightGateway(Rpc(), "a" * 64)
        with self.assertRaises(light_gateway.SelfReservationNotAdmitted) as verdict:
            gateway._call("pgnpreviewticketlane", [])
        self.assertEqual(str(verdict.exception), "Core read pgnpreviewticketlane failed")  # Same text as before.
        with self.assertRaises(light_gateway.CoreObservationError) as other:
            gateway._call("getblockchaininfo", [])
        self.assertNotIsInstance(other.exception, light_gateway.SelfReservationNotAdmitted)

        def planned_report(payload):
            gateway._call("pgnpreviewticketlane", [])

        with self.assertLogs(level="WARNING"):
            status, body = loopback_http.work_operation_result(planned_report, {})
        self.assertEqual((status, body), (loopback_http.HTTPStatus.SERVICE_UNAVAILABLE,
                                          {"schema": "PGN_LIGHT_ERROR_V1", "error": "self_reservation_not_admitted"}))

    def test_success_logs_nothing(self):
        status, body = loopback_http.work_operation_result(lambda payload: {"ok": True}, {})
        self.assertEqual((status, body), (loopback_http.HTTPStatus.OK, {"ok": True}))
        self.assertEqual(loopback_http._refusals_logged, {})

    def test_memory_is_bounded(self):
        lines = loopback_http._REFUSAL_LOG_LINES
        loopback_http._REFUSAL_LOG_LINES = 10 ** 6
        try:
            for index in range(loopback_http._REFUSAL_LOG_MEMORY + 10):
                def route(payload, index=index):
                    raise InvalidScope("reason %d" % index)
                with self.assertLogs(level="WARNING"):
                    loopback_http.work_operation_result(route, {})
        finally:
            loopback_http._REFUSAL_LOG_LINES = lines
        self.assertLessEqual(len(loopback_http._refusals_logged), loopback_http._REFUSAL_LOG_MEMORY)

    def test_a_neighbour_cannot_flood_the_log(self):
        # Audit L2: a reason with variable text is a new reason each time; the log keeps 30 lines in ten minutes.
        with self.assertLogs(level="WARNING") as logs:
            for index in range(200):
                def route(payload, index=index):
                    raise InvalidScope("Core refused the opening: line one\nline %d" % index)
                status, body = loopback_http.work_operation_result(route, {})
                self.assertEqual(body["error"], "invalid_scope")
        self.assertEqual(len(logs.output), loopback_http._REFUSAL_LOG_LINES)
        self.assertTrue(all("\n" not in line for line in logs.output))
        self.assertEqual(loopback_http._refusal_window["held"], 200 - loopback_http._REFUSAL_LOG_LINES)
        # The next window first says how many were held back.
        loopback_http._refusal_window["start"] -= loopback_http._REFUSAL_LOG_SECONDS
        with self.assertLogs(level="WARNING") as logs:
            loopback_http.work_operation_result(lambda payload: (_ for _ in ()).throw(InvalidScope("later")), {})
        self.assertIn("170 other distinct refusals", logs.output[0])

    def test_a_failing_log_never_changes_the_answer(self):
        # Audit L1: the HTTP thread and the native work thread share the log; it must never raise.
        class Broken(InvalidScope):
            def __str__(self):
                raise RuntimeError("dictionary changed size during iteration")

        def route(payload):
            raise Broken()
        status, body = loopback_http.work_operation_result(route, {})
        self.assertEqual((status, body["error"]), (loopback_http.HTTPStatus.BAD_REQUEST, "invalid_scope"))

    def test_two_threads_refusing_together_both_get_their_answer(self):
        import threading
        answers = []

        def worker(offset):
            for index in range(300):
                def route(payload, index=index):
                    raise InvalidScope("reason %d" % (offset + index))
                answers.append(loopback_http.work_operation_result(route, {})[1]["error"])
        threads = [threading.Thread(target=worker, args=(n * 1000,)) for n in range(4)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        self.assertEqual(answers, ["invalid_scope"] * 1200)
        self.assertLessEqual(len(loopback_http._refusals_logged), loopback_http._REFUSAL_LOG_MEMORY)


class MinerDetail(unittest.TestCase):
    def test_a_file_error_leaves_its_path_out(self):
        # Audit L3: the path carries the Windows user name.
        error = FileNotFoundError(2, "No such file or directory", "C:/Users/someone/AppData/Local/PGN/x.json")
        detail = error_detail(error)
        self.assertEqual(detail["error"], "FileNotFoundError")
        self.assertNotIn("someone", detail["text"])
        self.assertIn("No such file", detail["text"])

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
