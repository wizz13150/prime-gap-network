"""Tab 02 uses evidence for this exact report, separately from payment."""
from contextlib import closing
from hashlib import sha256
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
from types import SimpleNamespace
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from compact_gold_rosettes import CompactGoldRosettes
from gold_audit_proof import GoldReport
from horizon_gold_proof import compact
from planned_work_gateway import PlannedWorkGateway
from ticket_intent import _id, _tagged_hash

CHAIN, HEAD, REQUEST, OTHER = (f"{n:02x}" * 32 for n in range(1, 5))
OWNER = "0014" + "56" * 20
START, WIDTH = 150_000_000_000_000_000_000, 250_000_000_000_000
TICKET = _id(_tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(REQUEST)))


def field(data):
    return compact(len(data)) + data


def integer(n):
    return field(n.to_bytes((n.bit_length() + 7) // 8, "big"))


def evidence(record=0, gap=1250, combined=False):
    segment = (b"PGN segment result V1\0" + TICKET + integer(START) + integer(WIDTH)
               + compact(100) + compact(0) + compact(2)
               + integer(11) + integer(1250) + compact(26) + integer(42) + integer(1210) + compact(26))
    siblings = [bytes([j]) * 32 for j in range(7)]
    node = sha256(segment).digest()
    for sibling in siblings:
        node = sha256(b"PGN result node V1\0" + node + sibling).digest()
    root = sha256(b"PGN range root V1\0" + TICKET + integer(START) + integer(WIDTH) + compact(100) + node).digest()
    certificate = b"PGN certified gap V1\0" + integer(START + 11) + integer(gap)
    suffix = b""
    if combined:
        suffix = root + bytes.fromhex(OTHER)
        root = sha256(b"PGN/GOLD-SCIENTIFIC-ROOT/2\0" + suffix).digest()
    entry = (_id(REQUEST) + (int(combined) << 31).to_bytes(4, "little") + compact(record) + compact(7)
             + b"".join(siblings) + field(segment) + field(certificate) + suffix)
    return entry, root.hex()


class Display(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = str(Path(folder.name) / "claims.sqlite")
        self.gateway = PlannedWorkGateway.__new__(PlannedWorkGateway)
        self.gateway.genesis = CHAIN
        self.gateway._gold_plan_cache = None
        self.queue = CompactGoldRosettes(self.gateway, self.path, clock=lambda: 50000)
        self.gateway.gold_settlement = SimpleNamespace(rosettes=self.queue)
        self.gateway._call = lambda *a: self.fail("Extra network call for tab 02")
        self.head = dict(head_hash=HEAD, head_height=42)
        self.view = self.page()

    def page(self, combined=False):
        root = evidence(combined=combined)[1]
        r = GoldReport(CHAIN, REQUEST, 0, 0, OWNER, OTHER, root)
        identity = r.identity[::-1].hex()
        lease = dict(request=OTHER, ticket_request=REQUEST, miner_script=OWNER, report_root=identity,
                     start=str(START), end=str(START + WIDTH), ticket_number="1", settlement_height=41)
        row = dict(request_id=OTHER, ticket_request=REQUEST, ticket=TICKET.hex(), miner_script=OWNER,
                   report_root=identity, scientific_accepted=True, height=41, block=OTHER, state="audits_passed")
        audit = dict(request_id=OTHER, miner_script=OWNER, report_root=identity, audited=True, details_root=root,
                     jobs=[dict(slot=i, state="passed", issued=40, passed_height=41) for i in range(2)])
        return dict(kind="tickets", state=dict(genesis=CHAIN, height=42, bestblockhash=HEAD, leases=[lease],
                                               range_origin=str(START), ticket_width=str(WIDTH), range_limit=str(START + WIDTH)),
                    reports=[row], audits=[audit])

    def insert(self, entry, early=False, received=50000, genesis=CHAIN):
        with closing(sqlite3.connect(self.path)) as db, db:
            if early:
                db.execute("INSERT INTO compact_gold_rosette_early VALUES(?,?,?,?)",
                           (genesis, REQUEST, entry, received))
            else:
                db.execute("INSERT INTO compact_gold_rosette_claims VALUES(?,?,?)",
                           (genesis, sha256(entry).hexdigest(), entry))

    def preview(self):
        self.gateway._add_rosette_previews(self.view, self.head)
        return self.view["reports"][0].get("rosette_preview")

    def test_normal_first_page_before_and_after_a_proof(self):
        calls = []
        gateway = self.gateway
        gateway.archive_free_gold, gateway.audit_queue, gateway.ticket_assignments = True, None, None
        gateway._ready_head = lambda *a: dict(self.head, genesis=CHAIN, ready=True)
        gateway._scientific_coverage_at = gateway._next_unissued_tickets = lambda head: None
        gateway.gold_settlement.batches = SimpleNamespace(pending_work=lambda *a, **k: (None, []))

        def core(method, params):
            calls.append(method)
            if method == "getblockhash":
                return OTHER
            if method == "getblock":
                return dict(tx=[])
            self.assertEqual(method, "getpgnworkview")
            page = self.page()
            page.update(schema="PGN_WORK_VIEW_V1", offset=0, limit=100)
            page["state"].update(active_lease_count=1)
            page["state"]["leases"][0]["request"] = REQUEST
            return page

        gateway._call = core
        payload = dict(head_hash=HEAD, kind="tickets", offset=0, limit=100)
        self.assertNotIn("rosette_preview", gateway.work_view(payload)["view"]["reports"][0])
        # Compare two visits with the same signed-hour cache state.
        calls.clear()
        self.assertNotIn("rosette_preview", gateway.work_view(payload)["view"]["reports"][0])
        expected = calls.copy()
        calls.clear()
        self.insert(evidence()[0])
        page = gateway.work_view(payload)["view"]
        self.assertEqual(page["reports"][0]["rosette_preview"]["pairs"], [[str(START + 11), "1250"]])
        self.assertEqual(calls, expected)
        self.assertEqual(calls.count("getpgnworkview"), 1)

    def test_exact_record_repeated_at_a_second_stage(self):
        entry, _ = evidence()
        self.insert(entry)
        self.insert(entry, early=True)
        self.view["audits"][0]["jobs"][0]["passed_height"] = 40
        result = self.preview()
        self.assertEqual(result["pairs"], [[str(START + 11), "1250"]])
        self.assertEqual(result["request"], REQUEST)
        self.assertEqual(result["head"], HEAD)
        self.assertEqual(result["report_root"], self.view["reports"][0]["report_root"])
        with closing(sqlite3.connect(self.path)) as db:
            for table in ("claims", "early"):
                self.assertEqual(db.execute("SELECT COUNT(*) FROM compact_gold_rosette_" + table).fetchone(), (1,))

    def test_no_attribution_when_two_observed_generations_share_the_proof(self):
        self.insert(evidence()[0])
        rival = "0014" + "23" * 20
        self.view["reports"].append(dict(self.view["reports"][0], request_id=HEAD, miner_script=rival, report_root=OTHER))
        self.view["audits"].append(dict(self.view["audits"][0], request_id=HEAD, miner_script=rival, report_root=OTHER))
        leases = self.view["state"]["leases"]
        leases.append(dict(leases[0], request=HEAD, miner_script=rival, report_root=OTHER))
        self.assertIsNone(self.preview())
        self.assertNotIn("rosette_preview", self.view["reports"][1])

    def test_second_record_different_certificate_or_wrong_branch(self):
        self.insert(evidence(record=1)[0])
        self.insert(evidence(gap=1248)[0])
        self.insert(evidence()[0][:-1])
        self.assertIsNone(self.preview())

    def test_different_holder_root_range_or_tip(self):
        self.insert(evidence()[0])
        for table, field, value in (("reports", "ticket_request", HEAD), ("reports", "miner_script", "00"),
                                    ("reports", "report_root", OTHER), ("reports", "ticket", OTHER),
                                    ("audits", "details_root", OTHER), ("audits", "report_root", OTHER),
                                    ("audits", "miner_script", "00"), ("leases", "start", str(START + 1)),
                                    ("leases", "ticket_number", "2")):
            self.view = self.page()
            (self.view["state"] if table == "leases" else self.view)[table][0][field] = value
            self.assertIsNone(self.preview(), field)
        self.view = self.page()
        self.view["state"]["bestblockhash"] = OTHER
        self.assertIsNone(self.preview())

    def test_legacy_empty_or_over_budget(self):
        self.assertIsNone(self.preview())
        self.insert(evidence()[0])
        self.view["extra"] = "x" * 524288
        self.assertIsNone(self.preview())
        self.view = self.page()
        self.gateway.gold_settlement = None
        self.assertIsNone(self.preview())

    def test_combined_generation_and_reorganisation(self):
        self.insert(evidence(combined=True)[0])
        self.assertIsNone(self.preview())
        self.view = self.page(combined=True)
        self.assertEqual(self.preview()["pairs"], [[str(START + 11), "1250"]])
        self.head["head_hash"] = OTHER
        self.assertIsNone(self.preview())

    def test_early_requires_exact_local_generation_however_late(self):
        self.insert(evidence()[0], early=True)
        self.view["audits"] = []
        row = self.view["reports"][0]
        row.update(source="gateway_pending", scientific_accepted=False)
        row.pop("ticket")
        lease = self.view["state"]["leases"][0]
        lease.update(source="gateway_pending")
        lease.pop("settlement_height")
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("CREATE TABLE compact_gold_reports(genesis,request_id,range_hex,round,actor_script,count_root,scientific_root)")
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?)", (CHAIN, REQUEST, "0", 0, OWNER, OTHER, evidence()[1]))
        self.assertEqual(self.preview()["pairs"], [[str(START + 11), "1250"]])
        row["report_root"] = lease["report_root"] = OTHER
        self.assertIsNone(self.preview())
        self.view = self.page()
        self.queue.clock = lambda: 100000
        self.assertEqual(self.preview()["pairs"], [[str(START + 11), "1250"]], "it still waits for its block")

    def test_a_report_of_the_moved_search_keeps_its_rosettes(self):
        # 23 Dec 2026: ticket number 1 is range 5000 of the chain. The report signs 5000, the page shows 1.
        moved = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"
        self.gateway.genesis = self.view["state"]["genesis"] = moved
        self.insert(evidence()[0], genesis=moved)
        root = GoldReport(moved, REQUEST, 5000, 0, OWNER, OTHER, evidence()[1]).identity[::-1].hex()
        row, lease = self.view["reports"][0], self.view["state"]["leases"][0]
        row.update(source="gateway_pending", scientific_accepted=False, report_root=root)
        row.pop("ticket")
        self.view["audits"][0]["report_root"] = root
        lease.update(source="gateway_pending", report_root=root)
        lease.pop("settlement_height")
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("CREATE TABLE compact_gold_reports(genesis,request_id,range_hex,round,actor_script,count_root,scientific_root)")
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?)", (moved, REQUEST, "1388", 0, OWNER, OTHER, evidence()[1]))
        self.assertEqual(self.preview()["pairs"], [[str(START + 11), "1250"]])


if __name__ == "__main__":
    unittest.main()
