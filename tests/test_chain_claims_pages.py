"""Tab 02 pages: every Gold claimed in the chain shows once, past the first page and past 100 Golds.

96a7e37 added the claimed Golds waiting for their audits to the first page only, in the room Core's audited
Golds left: past 100 Golds (or 100 audited ones) the waiting Golds no longer showed (reviewer, 9 Dec 2026).
They now take their place in the page order like the live tickets: Core's audited page is shifted by all of
them, and the total counts them on every page.
"""
import os
from pathlib import Path
import sys
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from planned_work_gateway import PlannedWorkGateway, InvalidScope, HeadChanged, CoreObservationError  # noqa: E402

GENESIS, HEAD, HEIGHT = "7" * 64, "b" * 64, 200
OWNER = "0014" + "2" * 40


def request(n):
    return "%064x" % (n + 1)


class TicketSeries(unittest.TestCase):
    def setUp(self):
        self.gateway = Gateway(0, 0)
        self.calls = []
        self.payload = dict(kind="ticket_series", head_hash=HEAD, offset=198, limit=2048)
        self.reply = dict(schema="PGN_WORK_VIEW_V1", kind="ticket_series", offset=198, limit=2048,
                          state=dict(genesis=GENESIS, height=HEIGHT, bestblockhash=HEAD),
                          blocks=[[1700000123, 0], [1700000100, 3]], previous=GENESIS)

        def rpc(method, params):
            self.calls.append((method, params))
            return self.reply

        self.gateway._call = rpc
        self.gateway.gold_settlement = None  # never touch the pending queue

    def test_only_confirmed_counts_at_one_head(self):
        result = self.gateway.work_view(self.payload)
        self.assertEqual(self.calls, [("getpgnworkview", ["ticket_series", 198, 2048])])
        self.assertEqual(result["view"], self.reply)
        self.reply["state"]["bestblockhash"] = "c" * 64
        with self.assertRaises(HeadChanged):
            self.gateway.work_view(self.payload)

    def test_reject_partial_or_invalid(self):
        for bad in ([], [[1, 0]], [[1, 0], [2, -1]], [[0, 1], [1, 2]], [[1, True], [2, 0]]):
            self.reply["blocks"] = bad
            with self.assertRaises(CoreObservationError):
                self.gateway.work_view(self.payload)
        for override in (dict(offset=201), dict(offset=-1), dict(limit=2049), dict(request_id=HEAD)):
            with self.assertRaises(InvalidScope):
                self.gateway.work_view({**self.payload, **override})


class Claims:
    """chain_gold_claims.ChainGoldClaims.pending, newest first."""

    def __init__(self, count):
        self.rows = [dict(height=HEIGHT - n, block="%064x" % (5000 + n), range=1000 - n,
                          draw=dict(request_id=request(n), report_id="%064x" % (9000 + n), owner=OWNER,
                                    start=str(10 * n + 10), end=str(10 * n + 20)))
                     for n in range(count)]

    def pending(self, head, exclude):
        return [row for row in self.rows if row["draw"]["request_id"] not in exclude]

    def gold_blocks(self):
        return {}


class Batches:
    def pending_work(self, head, newest_first):
        return None, []


class Gateway(PlannedWorkGateway):
    def __init__(self, claims, audited):
        self.genesis, self.archive_free_gold, self.audit_queue = GENESIS, True, None
        self.ticket_assignments = None
        self.gold_settlement = type("Settlement", (), {"batches": Batches()})()
        self._chain_claims = Claims(claims)
        self.audited = [request(10_000 + n) for n in range(audited)]

    def _ready_head(self, expected, operation):
        return dict(genesis=GENESIS, head_hash=HEAD, head_height=HEIGHT, ready=True)

    def _scientific_coverage_at(self, head):
        return None

    def _next_unissued_tickets(self, head):
        return None

    def _call(self, method, params):
        assert method == "getpgnworkview", method
        kind, offset, limit, request_id = params
        rows = self.audited[offset:offset + limit]
        return dict(schema="PGN_WORK_VIEW_V1", kind=kind, request_id=request_id, offset=offset, limit=limit,
                    state=dict(genesis=GENESIS, height=HEIGHT, bestblockhash=HEAD, active_lease_count=len(self.audited),
                               leases=[dict(request=r, state="audits_passed") for r in rows]),
                    reports=[dict(request_id=r) for r in rows], audits=[dict(request_id=r, audited=True) for r in rows])


class Pages(unittest.TestCase):
    def read_all(self, gateway, limit):
        seen, offset = [], 0
        while True:
            page = gateway.work_view(dict(head_hash=HEAD, kind="tickets", offset=offset, limit=limit))["view"]
            leases = page["state"]["leases"]
            self.assertLessEqual(len(leases), limit)
            self.assertEqual(len(leases), len(page["reports"]))
            total = page["state"]["active_lease_count"]
            seen += [lease["request"] for lease in leases]
            offset += limit
            if offset >= total:
                return seen, total

    def test_every_gold_once_across_pages(self):
        gateway = Gateway(claims=130, audited=20)
        seen, total = self.read_all(gateway, 100)
        self.assertEqual(total, 150)
        self.assertEqual(len(seen), 150)
        self.assertEqual(len(set(seen)), 150, "no Gold twice")
        self.assertEqual(seen[:130], [request(n) for n in range(130)], "waiting Golds first, newest first")
        self.assertEqual(seen[130:], gateway.audited)

    def test_waiting_golds_show_past_100_audited(self):
        seen, total = self.read_all(Gateway(claims=5, audited=120), 100)
        self.assertEqual(total, 125)
        self.assertEqual(seen[:5], [request(n) for n in range(5)])
        self.assertEqual(len(set(seen)), 125)

    def test_small_pages(self):
        gateway = Gateway(claims=7, audited=4)
        seen, total = self.read_all(gateway, 3)
        self.assertEqual((total, len(seen), len(set(seen))), (11, 11, 11))

    def test_the_chain_draw_is_never_violet(self):
        """Alex, 17 Dec 2026: violet only once a miner took the audit; the chain's draw alone stays orange."""
        gateway = Gateway(claims=4, audited=0)
        auditor, other = "0014" + "3" * 40, "0014" + "4" * 40
        rows = gateway._chain_claims.rows
        rows[0]["draw"].update(beacon="c" * 64, ranked=[auditor, other, OWNER], window=2, solo=False)
        rows[1]["draw"].update(beacon="d" * 64, ranked=[auditor], window=1, solo=True)
        rows[3]["draw"].update(beacon="e" * 64, ranked=[], window=2, solo=True)
        page = gateway.work_view(dict(head_hash=HEAD, kind="tickets", offset=0, limit=10))["view"]
        jobs = {audit["request_id"]: audit["jobs"] for audit in page["audits"]}
        self.assertEqual([jobs[request(n)] for n in range(4)], [[], [], [], []], "drawn, nobody took them: orange")

    def test_answers_fill_the_dots_and_the_hour_returns_the_row_to_orange(self):
        """Alex, 10 Dec 2026: an answer fills its dot (blue) live; at E = issue + 1 h, back to orange."""
        import time as clock
        gateway = Gateway(claims=3, audited=0)
        auditor, other = "0014" + "3" * 40, "0014" + "4" * 40
        rows = gateway._chain_claims.rows
        now = int(clock.time())
        for n, row in enumerate(rows):
            row["draw"].update(beacon="c" * 64, ranked=[auditor, other], window=2, solo=False)
        rows[0]["deadline"] = now + 1800      # E still ahead, one answer given
        rows[1]["deadline"] = now - 1         # E passed, one answer given
        rows[2]["deadline"] = None            # no readable hour: no expiry, no invented time

        class Service:
            def answer_progress(self, request_id):
                # One author's answer covers both slots (open_gold_audits.answer): the real shape is (actor, 2).
                return True, ([(other, 2)] if request_id in (request(0), request(1)) else [])

        gateway.open_audits = Service()
        page = gateway.work_view(dict(head_hash=HEAD, kind="tickets", offset=0, limit=10))["view"]
        jobs = {audit["request_id"]: audit["jobs"] for audit in page["audits"]}
        leases = {lease["request"]: lease for lease in page["state"]["leases"]}
        self.assertEqual([(j["slot"], j["actor"], j["state"], j["expired"]) for j in jobs[request(0)]],
                         [(0, other, "committed", False)])
        self.assertTrue(all(j["expired"] for j in jobs[request(1)]), "at E every audit returns to the pool")
        self.assertEqual(jobs[request(2)], [], "no answer yet: orange")
        self.assertEqual(leases[request(0)]["deadline_time"], now + 1800)
        self.assertEqual(leases[request(0)]["issued_time"], now + 1800 - 3600)
        self.assertEqual(leases[request(0)]["compute_deadline_source"], "issuer_hour")
        self.assertNotIn("deadline_time", leases[request(2)])

    def test_one_answer_is_one_dot_outside_solo_and_two_in_solo(self):
        import time as clock
        gateway = Gateway(claims=3, audited=0)
        auditor, other = "0014" + "3" * 40, "0014" + "4" * 40
        rows = gateway._chain_claims.rows
        rows[0]["draw"].update(beacon="c" * 64, ranked=[auditor, other], window=2, solo=False)
        rows[1]["draw"].update(beacon="d" * 64, ranked=[auditor], window=1, solo=True)
        rows[2]["draw"].update(beacon="e" * 64, ranked=[auditor, other], window=2, solo=False)
        answers = {request(0): [(other, 2)], request(1): [(auditor, 2)], request(2): [(OWNER, 2), (auditor, 2)]}

        class Service:
            def answer_progress(self, request_id):
                return True, answers.get(request_id, [])

        gateway.open_audits = Service()
        page = gateway.work_view(dict(head_hash=HEAD, kind="tickets", offset=0, limit=10))["view"]
        jobs = {audit["request_id"]: [(j["actor"], j["state"]) for j in audit["jobs"]] for audit in page["audits"]}
        self.assertEqual(jobs[request(0)], [(other, "committed")], "one answer: 1/2")
        self.assertEqual(jobs[request(1)], [(auditor, "committed")] * 2, "solo: one author fills both")
        self.assertEqual(jobs[request(2)], [(auditor, "committed")], "the miner never counts")


if __name__ == "__main__":
    unittest.main()


class NewestFirst(unittest.TestCase):
    def test_rows_follow_the_issue_hour_never_the_colour(self):
        # Alex, 17 Dec: 09:13, 09:08, 08:51, 08:56 is disorder; one list, the newest ticket first.
        gateway = Gateway(claims=3, audited=3)
        hours = {request(0): 1000, request(1): 4000, request(2): 2000}
        settled = iter([5000, 3000, 1500])

        def signed_hours(view):
            for lease in view["state"]["leases"]:
                lease["deadline_time"] = hours.get(lease["request"]) or next(settled)

        gateway._add_settled_signed_hours = signed_hours
        page = gateway.work_view(dict(head_hash=HEAD, kind="tickets", offset=0, limit=100))["view"]
        times = [lease["deadline_time"] for lease in page["state"]["leases"]]
        self.assertEqual(times, sorted(times, reverse=True))
        self.assertEqual(len(times), 6)
