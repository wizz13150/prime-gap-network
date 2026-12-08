"""Every ticket issued shows on the Tickets + audits page, even before its report (Robert, 8 December 2026).

The page listed only reported tickets and settled ones: a ticket held by a miner without a report yet was
missing. The issuer now puts its live unreported tickets at the top of the page, newest issue first, with
their range from the issuer's own signed grant. A ticket given back at its hour, or past it, is not live.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_issued_tickets_listed.py
"""
from contextlib import closing
import json
import os
from pathlib import Path
import sqlite3
from struct import pack
import sys
import tempfile
from types import SimpleNamespace
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from open_ticket_assignments import OpenTicketAssignments  # noqa: E402
from planned_work_gateway import PlannedWorkGateway  # noqa: E402

GENESIS, ANCHOR, EPOCH = "7" * 64, "a" * 64, "epoch"
ISSUER, OWNER = "0014" + "1" * 40, "0014" + "2" * 40
HOUR, START = 3600, 1_800_000_000


class LiveTickets(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.database = Path(folder.name) / "issuer.sqlite"
        self.tickets = OpenTicketAssignments(self.database, SimpleNamespace(script=ISSUER), clock=lambda: START)
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("""CREATE TABLE active_work_grants (genesis TEXT NOT NULL, epoch TEXT NOT NULL,
                head TEXT NOT NULL, proof TEXT NOT NULL, data TEXT NOT NULL, PRIMARY KEY (genesis,epoch,head,proof))""")

    def issue(self, request, physical, issued, *, submitted=0, expires=None):
        proof = f"{physical:04x}" * 30
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("""INSERT INTO work_epoch_leases
                (epoch,owner,client_round,ordinal,proof,genesis,anchor,issuer,request_id,expires,submitted,issued_time)
                VALUES (?,?,?,?,?,?,?,?,?,?,?,?)""",
                       (EPOCH, OWNER, physical, pack("<Q", physical), proof, GENESIS, ANCHOR, ISSUER, request,
                        issued + 24 * HOUR if expires is None else expires, submitted, issued))
            for head in ("b" * 64, "c" * 64):  # the same grant seen on two heads is one ticket
                db.execute("INSERT INTO active_work_grants VALUES (?,?,?,?,?)",
                           (GENESIS, EPOCH, head, proof, json.dumps({"physical": physical, "proof": proof})))
        return proof

    def test_live_tickets_newest_first(self):
        self.issue("1" * 64, 7, START)
        self.issue("2" * 64, 3, START + 60)
        self.issue("3" * 64, 9, START - 2 * HOUR)  # past its hour
        self.issue("4" * 64, 5, START, submitted=1)  # reported: listed with the reports
        self.issue("5" * 64, 6, START, expires=START)  # given back
        self.assertEqual(self.tickets.live_unreported(GENESIS, START + 120),
                         [("2" * 64, OWNER, 3, START + 60), ("1" * 64, OWNER, 7, START)])
        self.assertEqual(self.tickets.live_unreported(GENESIS, START + 120, "1" * 64), [("1" * 64, OWNER, 7, START)])
        self.assertEqual(self.tickets.live_unreported(GENESIS, START + HOUR + 1), [("2" * 64, OWNER, 3, START + 60)])
        self.assertEqual(self.tickets.live_unreported(GENESIS, START + 60 + HOUR), [])

    def test_ticket_given_back_at_its_hour_is_not_live(self):
        proof = self.issue("1" * 64, 7, START)
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("INSERT INTO expired_gold_reports VALUES (?,?,?,?,?,NULL)",
                       (GENESIS, "1" * 64, proof, START + 30, "{}"))
        self.assertEqual(self.tickets.live_unreported(GENESIS, START + 60), [])


class Page(unittest.TestCase):
    def test_live_tickets_lead_the_page(self):
        gateway = object.__new__(PlannedWorkGateway)
        confirmed = {"request": "9" * 64, "ticket_number": "1", "start": "100", "end": "110"}
        view = {"state": {"leases": [confirmed], "active_lease_count": 40, "range_origin": "100",
                          "ticket_width": "10", "range_limit": "1000"}}
        gateway._prepend_assigned_work(view, [("1" * 64, OWNER, 3, START)], 2)
        state = view["state"]
        self.assertEqual(state["active_lease_count"], 42)
        self.assertEqual(state["leases"][0], {"request": "1" * 64, "ticket_number": "4", "start": "130", "end": "140",
                                              "miner_script": OWNER, "state": "assigned", "source": "gateway_pending"})
        self.assertEqual(state["leases"][1], confirmed)
        gateway._prepend_assigned_work(view, [], 1)
        self.assertEqual((state["active_lease_count"], len(state["leases"])), (43, 2))

    def test_pages_count_live_tickets_before_confirmed_ones(self):
        live = [(str(n) * 64, OWNER, 10 + n, START - n) for n in (1, 2, 3)]
        confirmed = [{"request": c * 64, "ticket_number": str(n + 1), "start": str(100 + 10 * n),
                      "end": str(110 + 10 * n)} for n, c in enumerate("abcde")]
        calls = []

        def core(method, params):
            if method == "getpgncoverage":
                return None
            kind, offset, limit, request = params
            calls.append((offset, limit))
            rows = confirmed[offset:offset + limit]
            return {"schema": "PGN_WORK_VIEW_V1", "kind": kind, "offset": offset, "limit": limit,
                    "request_id": request, "reports": [], "audits": [],
                    "state": {"genesis": GENESIS, "height": 9, "bestblockhash": "b" * 64, "leases": rows,
                              "active_lease_count": len(confirmed), "range_origin": "100", "ticket_width": "10",
                              "range_limit": "1000"}}

        head = {"head_hash": "b" * 64, "head_height": 9}
        gateway = object.__new__(PlannedWorkGateway)
        gateway.genesis, gateway.archive_free_gold, gateway.audit_queue = GENESIS, True, None
        gateway._ready_head = lambda expected, why: head
        gateway._call = core
        gateway.gold_settlement = SimpleNamespace(batches=SimpleNamespace(pending_work=lambda h, newest_first: (0, [])))
        gateway.ticket_assignments = SimpleNamespace(
            public_deadlines=lambda genesis, requests, display=False: {},
            live_unreported=lambda genesis, now, request=None: list(live))
        gateway._add_report_display_times = lambda leases, roots: None
        gateway._scientific_coverage_at = lambda head: None
        gateway._next_unissued_tickets = lambda head: None
        request = {"head_hash": "b" * 64, "kind": "tickets"}
        pages = [gateway.work_view({**request, "offset": offset, "limit": 2})["view"]["state"] for offset in (0, 2, 4)]
        self.assertEqual([[lease["request"][0] for lease in page["leases"]] for page in pages],
                         [["1", "2"], ["3", "a"], ["b", "c"]])
        self.assertEqual([page["active_lease_count"] for page in pages], [8, 8, 8])
        self.assertEqual(pages[0]["leases"][0]["state"], "assigned")
        self.assertEqual(calls[1:], [(0, 1), (1, 2)])
        found = gateway.work_view({**request, "offset": 0, "limit": 1, "request_id": "3" * 64})["view"]["state"]
        self.assertEqual([lease["request"] for lease in found["leases"]], ["3" * 64])
        self.assertEqual(found["leases"][0]["work_page_offset"], 0)


if __name__ == "__main__":
    unittest.main()
