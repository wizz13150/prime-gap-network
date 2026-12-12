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


class OwnReservation(unittest.TestCase):
    """Robert, 11 Dec 2026 (#dev, 23:04): "None of my ranges are appearing in the tickets and audits tab".

    On the issuer-free chain each miner signs its own reservation, kept in the node's self store, not in an
    issuer's register: the page never listed it, so a miner without a Gold yet saw nothing of its work."""

    FREE = "61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c"

    def gateway(self, pieces, reported=(), spent=(), window=range(150, 260), admitted=()):
        head = {"head_hash": "b" * 64, "head_height": 9}

        def core(method, params):
            kind, offset, limit, request = params
            return {"schema": "PGN_WORK_VIEW_V1", "kind": kind, "offset": offset, "limit": limit,
                    "request_id": request, "reports": [], "audits": [],
                    "state": {"genesis": self.FREE, "height": 9, "bestblockhash": "b" * 64, "leases": [],
                              "active_lease_count": 0, "range_origin": "100", "ticket_width": "10",
                              "range_limit": "100000"}}

        pending = [(None, 1, SimpleNamespace(request=request, owner=OWNER, identity=bytes(32), assigned_ticket=""), None) for request in reported]
        gateway = object.__new__(PlannedWorkGateway)
        gateway.genesis, gateway.archive_free_gold, gateway.audit_queue = self.FREE, True, None
        gateway._ready_head = lambda expected, why: head
        gateway._call = core
        gateway.gold_settlement = SimpleNamespace(batches=SimpleNamespace(
            pending_work=lambda h, newest_first: (len(pending), list(pending))))
        gateway.ticket_assignments = SimpleNamespace(
            public_deadlines=lambda genesis, requests, display=False: {},
            live_unreported=lambda genesis, now, request=None: [],
            self_signer=lambda genesis: SimpleNamespace(script=OWNER),
            self_store=lambda genesis: SimpleNamespace(live=lambda now: {piece.range: piece for piece in pieces},
                                                       spent=lambda owner: set(spent)))
        listed = tuple(window)
        gateway.self_reservations = SimpleNamespace(
            window=lambda: ("b" * 64, ANCHOR, listed),
            open_ranges=lambda observed, *candidates: set(listed) | (set(candidates) & set(admitted)))
        gateway._add_report_display_times = lambda leases, roots: None
        gateway._append_chain_claims = lambda view, rows, count: None
        gateway._chain_claim_rows = lambda head, known: []
        gateway._place_reports_on_gold_blocks = lambda view: None
        gateway._append_compact_pending_work = lambda view, rows, count: None
        gateway._scientific_coverage_at = lambda head: None
        gateway._next_unissued_tickets = lambda head: None
        return gateway

    @staticmethod
    def piece(request, owner, number, issued):
        return SimpleNamespace(request=request, owner=owner, range=number, issued=issued)

    def page(self, gateway, **extra):
        return gateway.work_view({"head_hash": "b" * 64, "kind": "tickets", "offset": 0, "limit": 20, **extra})

    def test_own_reservation_leads_the_page_with_its_hour(self):
        mine = self.piece("1" * 64, OWNER, 196, START)
        other = self.piece("2" * 64, ISSUER, 40, START)  # another miner's reservation relayed here
        state = self.page(self.gateway([mine, other]))["view"]["state"]
        self.assertEqual([lease["request"] for lease in state["leases"]], ["1" * 64])
        lease = state["leases"][0]
        self.assertEqual((lease["ticket_number"], lease["start"], lease["end"], lease["state"]),
                         ("197", "2060", "2070", "assigned"))
        self.assertEqual((lease["issued_time"], lease["deadline_time"]), (START, START + HOUR))
        self.assertEqual(state["active_lease_count"], 1)

    def test_a_reported_ticket_is_listed_once(self):
        mine = self.piece("1" * 64, OWNER, 196, START)
        state = self.page(self.gateway([mine], reported=["1" * 64]))["view"]["state"]
        self.assertEqual(state["leases"], [])

    def test_a_spent_or_claimed_reservation_is_not_held(self):
        """Review of c912007: a piece stays stored until its owner's next one or its hour. Once its report is
        staged here (spent), or its Gold is claimed in the chain (its range left the window), it is not held,
        even after the report left the pending list."""
        mine = self.piece("1" * 64, OWNER, 196, START)
        self.assertEqual(self.page(self.gateway([mine], spent=[196]))["view"]["state"]["leases"], [])
        self.assertEqual(self.page(self.gateway([mine], window=[150, 151]))["view"]["state"]["leases"], [])
        # Review of 860f641: on this chain the drawing list follows the highest Gold; a held range that
        # left the list but that Core still admits stays listed (the miner's own rule, open_ranges).
        moved = self.page(self.gateway([mine], window=[300, 301], admitted=[196]))["view"]["state"]["leases"]
        self.assertEqual([lease["ticket_number"] for lease in moved], ["197"])
        gateway = self.gateway([mine])
        gateway.self_reservations = None
        self.assertEqual(gateway._own_reservation_rows(START), [])

    def test_an_issuer_chain_lists_no_self_reservation(self):
        gateway = self.gateway([self.piece("1" * 64, OWNER, 196, START)])
        gateway.genesis = GENESIS
        self.assertEqual(gateway._own_reservation_rows(START), [])

    def test_a_store_without_self_identity_lists_nothing(self):
        gateway = self.gateway([])
        gateway.ticket_assignments.self_store = lambda genesis: None
        self.assertEqual(gateway._own_reservation_rows(START), [])


if __name__ == "__main__":
    unittest.main()
