"""The loopback server's owned-audit routes name real gateway methods.

When the application owns the work, its local miner's audit take and reply go to
GoldGateway.owned_compact_audit_take/_reply. The table that says so must name
POST routes that exist and methods the gateway defines, so a rename cannot
silently send the local miner back to the shared relay methods.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_loopback_owned_routes.py
"""
import os
from pathlib import Path
import sys
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from gold_gateway_server import GoldGateway  # noqa: E402
from loopback_http import OWNED_POST_OPERATIONS, POST_OPERATIONS  # noqa: E402


class OwnedRoutes(unittest.TestCase):
    def test_owned_routes_are_the_compact_audit_take_and_reply(self):
        self.assertEqual(set(OWNED_POST_OPERATIONS), {"/v1/compact-audit-take", "/v1/compact-audit-reply"})
        self.assertLessEqual(set(OWNED_POST_OPERATIONS), set(POST_OPERATIONS))

    def test_owned_routes_name_gateway_methods(self):
        for path, name in OWNED_POST_OPERATIONS.items():
            with self.subTest(path=path):
                self.assertTrue(callable(getattr(GoldGateway, name, None)), name)
                self.assertTrue(callable(getattr(GoldGateway, POST_OPERATIONS[path], None)))


if __name__ == "__main__":
    unittest.main(verbosity=1)
