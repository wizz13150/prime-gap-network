"""The gateway asks the Core for samples whose windows touch: no reported work falls between two.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_network_metrics_window.py
"""
import os
from pathlib import Path
import sys
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from planned_work_gateway import PlannedWorkGateway, network_metrics_window  # noqa: E402

HEAD = {"head_hash": "a" * 64, "head_height": 7}


class NetworkMetricsWindow(unittest.TestCase):
    def test_window_equals_the_step_and_never_drops_under_ten_minutes(self):
        self.assertEqual(network_metrics_window(604800), 2372)
        self.assertEqual(network_metrics_window(86400), 600)
        self.assertEqual(network_metrics_window(600), 600)
        for span in (600, 86400, 604800):
            self.assertGreaterEqual(network_metrics_window(span) * 255, span)
            self.assertLessEqual(network_metrics_window(span), 86400)

    def test_gateway_sends_that_window_to_the_core(self):
        calls = []
        gateway = PlannedWorkGateway.__new__(PlannedWorkGateway)
        gateway.genesis = "7" * 64
        gateway.archive_free_gold = False
        gateway._ready_head = lambda expected, what: dict(HEAD)

        def call(method, arguments):
            calls.append((method, arguments))
            return {"schema": "PGN_NETWORK_METRICS_V1", "genesis": gateway.genesis,
                    "bestblockhash": HEAD["head_hash"], "height": HEAD["head_height"]}

        gateway._call = call
        gateway.network_history({"head_hash": HEAD["head_hash"], "span": 604800})
        gateway.network_history({"head_hash": HEAD["head_hash"], "span": 86400})
        gateway.network_metrics()
        self.assertEqual(calls, [("getpgnnetworkmetrics", [256, 604800, 2372]),
                                 ("getpgnnetworkmetrics", [256, 86400, 600]),
                                 ("getpgnnetworkmetrics", [256, 600, 600])])


if __name__ == "__main__":
    unittest.main()
