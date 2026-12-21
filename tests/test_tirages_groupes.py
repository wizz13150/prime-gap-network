"""Every draw of a tip in one Core call (getpgngoldauditdraws), the others one by one as before.

Bench 52 (21 Dec 2026): at each block a node read about twenty draws one after another, each one reading the chain's
history again under cs_main: 12 to 14 s under load. The node now asks its Core once for every draw it lacks; a Core
without that call (an older one) is asked one draw at a time, as before.
"""

from pathlib import Path
import sys
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double  # noqa: F401  (the engine path)
import relay_open_audits as roa
from horizon_core_rpc import CoreRpcError

HEAD = "aa" * 32


def draw(n):
    return {"request_id": f"{n:064x}", "owner": "0014" + "11" * 20, "report_id": f"{n + 1:064x}", "audited": False}


class Rpc:
    def __init__(self, batch=True, broken=()):
        self.calls, self.batch, self.broken = [], batch, set(broken)

    def call(self, method, params):
        self.calls.append(method)
        if method == "getpgngoldauditdraws":
            if not self.batch:
                raise CoreRpcError(-32601, "Method not found")
            return [{"error": "unavailable"} if item["range"] in self.broken else draw(item["range"])
                    for item in params[1]]
        return draw(params[0])


def service(rpc, probed=True):
    s = roa.OpenAuditService.__new__(roa.OpenAuditService)
    s._lock, s.rpc = threading.RLock(), rpc
    if probed:
        s.probe_draws_call()
        rpc.calls.clear()
    s._draws, s._display_members, s._audited_draws = (None, {}), {}, {}
    return s


class DrawsInOneCall(unittest.TestCase):

    def test_twenty_draws_one_core_call(self):
        rpc = Rpc()
        s = service(rpc)
        s._draws = (HEAD, {})
        s._draws_ahead(HEAD, [(n, None) for n in range(20)])
        self.assertEqual([s._draw_at(HEAD, n, None, None) for n in range(20)], [draw(n) for n in range(20)])
        self.assertEqual(rpc.calls, ["getpgngoldauditdraws"])

    def test_at_a_new_tip_the_draws_are_kept_for_it(self):
        rpc = Rpc()
        s = service(rpc)
        s._draws = ("old", {(1, None, None): draw(99)})
        s._draws_ahead(HEAD, [(n, None) for n in range(4)])
        self.assertEqual([s._draw_at(HEAD, n, None, None) for n in range(4)], [draw(n) for n in range(4)])
        self.assertEqual(rpc.calls, ["getpgngoldauditdraws"])

    def test_a_draw_the_call_could_not_read_is_read_alone(self):
        rpc = Rpc(broken={3})
        s = service(rpc)
        s._draws = (HEAD, {})
        s._draws_ahead(HEAD, [(n, None) for n in range(5)])
        self.assertEqual(s._draw_at(HEAD, 3, None, None), draw(3))
        self.assertEqual(rpc.calls, ["getpgngoldauditdraws", "getpgngoldauditdraw"])

    def test_an_older_core_is_asked_one_by_one(self):
        rpc = Rpc(batch=False)
        s = service(rpc)
        self.assertFalse(s.draws_call)
        s._draws_ahead(HEAD, [(n, None) for n in range(3)])
        self.assertEqual([s._draw_at(HEAD, n, None, None) for n in range(3)], [draw(n) for n in range(3)])
        self.assertEqual(rpc.calls, ["getpgngoldauditdraw"] * 3)

    def test_a_core_never_probed_is_asked_one_by_one(self):
        rpc = Rpc()
        s = service(rpc, probed=False)
        s._draws_ahead(HEAD, [(n, None) for n in range(3)])
        self.assertEqual([s._draw_at(HEAD, n, None, None) for n in range(3)], [draw(n) for n in range(3)])
        self.assertEqual(rpc.calls, ["getpgngoldauditdraw"] * 3)

    def test_a_report_member_is_sent_as_the_report_argument(self):
        seen = []
        rpc = Rpc()
        s = service(rpc)
        rpc.call = lambda method, params: seen.append(params) or [draw(7)]
        s._draws = (HEAD, {})
        member = {"block": "bb" * 32, "request_id": "07" * 32, "report_id": "08" * 32, "owner": "0014" + "11" * 20}
        s._draws_ahead(HEAD, [(7, member)])
        self.assertEqual(seen, [[HEAD, [{"range": 7, "report": member}]]])
        self.assertEqual(s._draw_at(HEAD, 7, None, member), draw(7))


if __name__ == "__main__":
    unittest.main()
