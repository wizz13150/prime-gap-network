"""Audit handed to a paired device: light_audit_handoff.LightAuditHandoff.

A light miner that audits for a paired device reads one staged request from
audit-handoff.json, rebuilds the exact jobs from the gateway (both auditors must
see the same signed scope), runs them on the resident engine and writes a receipt.
It never signs anything. The fake gateway here can answer right, wrong or not at all.
(Code audit I13: the module had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_light_audit_handoff.py
"""
import json
import os
from pathlib import Path
from subprocess import CalledProcessError
import sys
import tempfile
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from light_audit_handoff import LightAuditHandoff  # noqa: E402
from light_work_client import WorkConnectionError  # noqa: E402
from report_commitment import digest  # noqa: E402

GENESIS, HEAD = "ab" * 32, "cd" * 32
REQUEST, TICKET, ROOT, SEED = "e1" * 32, "e2" * 32, "e3" * 32, "e4" * 32
OWNER = "0014" + "aa" * 20
AUDITORS = ("0014" + "bb" * 20, "0014" + "cc" * 20)
BASE = 2**66


def slot_ranges(slot):
    return [{"index": 2 * i + slot, "start": str(BASE + 1000 * (2 * i + slot)),
             "end": str(BASE + 1000 * (2 * i + slot) + 500)} for i in range(5)]


class FakeClient:
    def __init__(self):
        self.genesis = GENESIS
        self.ready = True
        self.calls = []
        self.assignment_changes = {}
        self.quote_changes = {}
        self.fail = None

    def status(self):
        if self.fail:
            raise self.fail
        return {"ready": self.ready, "head_hash": HEAD}

    def planned_audit_ticket(self, script, head, cursor, pending_only):
        self.calls.append(("ticket", script, head, cursor, pending_only))
        slot = AUDITORS.index(script)
        job = dict(request_id=REQUEST, owner=OWNER, range="5", quotes=["q1", "q2"], slot=slot, round=3,
                   report_root=ROOT, report_signature="sig", ticket_id=TICKET)
        change = self.assignment_changes.get(slot, {})
        return None if change is None else {**job, **change}

    def planned_work(self, genesis, owner, round_index, head, **options):
        self.calls.append(("work", genesis, owner, round_index, head, options))
        quote = dict(request_id=REQUEST, ticket_id=TICKET, audit_seed=SEED, target_numerator="21",
                     target_denominator="1", audit_slots=[slot_ranges(0), slot_ranges(1)])
        return {**quote, **self.quote_changes}


def report_for(job, counts=None):
    body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", start=job["start"], end=job["end"],
                positions=str(int(job["end"]) - int(job["start"])), ticket_id=job["ticket_id"],
                policy_sha256=job["threshold_policy"]["sha256"], counts=counts or ["1"] * 100, best=[])
    return dict(network_accepted=False, body=body, sha256=digest(body))


class Case(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.state = Path(tmp.name)
        self.client = FakeClient()
        self.errors, self.runs = [], []
        self.run_jobs = self.honest
        self.handoff = LightAuditHandoff(self.state, self.client, OWNER, AUDITORS,
                                         lambda jobs, label: self.run_jobs(jobs, label), self.errors.append)

    def honest(self, jobs, label):
        self.runs.append((label, [job["ticket_id"] for job in jobs]))
        return [report_for(job) for job in jobs]

    def write(self, **changes):
        request = dict(schema="PGN_LOCAL_AUDIT_HANDOFF_V1", genesis=GENESIS, request_id=REQUEST, range="5")
        request.update(changes)
        (self.state / "audit-handoff.json").write_text(json.dumps(request), encoding="utf-8")

    def receipt(self):
        return self.state / "audit-handoff-receipts" / (REQUEST + ".json")


class Prepare(Case):
    def test_no_request_is_quiet(self):
        self.assertIsNone(self.handoff.prepare())
        self.assertEqual((self.errors, self.client.calls), ([], []))

    def test_a_valid_request_rebuilds_both_slots(self):
        self.write()
        prepared = self.handoff.prepare()
        self.assertIsNotNone(prepared)
        raw, done, head, request, seed, root, batches = prepared
        self.assertEqual((done, head, request, seed, root), (self.receipt(), HEAD, REQUEST, SEED, ROOT))
        self.assertEqual([b[0] for b in batches], [tuple(range(0, 10, 2)), tuple(range(1, 10, 2))])
        self.assertTrue(all(len(b[1]) == 5 for b in batches))
        tickets = [(s[0], s[3], s[4]) for s in self.client.calls if s[0] == "ticket"]
        self.assertEqual(tickets, [("ticket", 4, True)] * 2)
        work = [s for s in self.client.calls if s[0] == "work"][0]
        self.assertEqual(work[1:5], (GENESIS, OWNER, 3, HEAD))
        self.assertEqual(work[5]["genesis_audit_quotes"], ["q1", "q2"])
        self.assertEqual(self.errors, [])

    def test_range_zero_asks_without_a_cursor(self):
        self.write(range="0")
        for slot in (0, 1):
            self.client.assignment_changes[slot] = {"range": "0"}
        self.assertIsNotNone(self.handoff.prepare())
        self.assertEqual({s[3] for s in self.client.calls if s[0] == "ticket"}, {None})

    def test_a_finished_request_is_not_done_twice(self):
        self.write()
        self.receipt().parent.mkdir()
        self.receipt().write_text("{}", encoding="utf-8")
        self.assertIsNone(self.handoff.prepare())
        self.assertEqual(self.client.calls, [])

    def test_a_gateway_that_is_not_ready_is_waited_for(self):
        self.write()
        self.client.ready = False
        self.assertIsNone(self.handoff.prepare())
        self.assertEqual(self.errors, [])

    def test_a_scope_not_yet_visible_is_waited_for_quietly(self):
        self.write()
        for change in (None, {"request_id": "f0" * 32}, {"owner": AUDITORS[0]}, {"range": "6"}, {"quotes": []}):
            self.client.assignment_changes = {1: change}
            with self.subTest(change=change):
                self.assertIsNone(self.handoff.prepare())
        self.assertEqual(self.errors, [])

    def test_refusals_are_reported(self):
        cases = {
            "same slot twice": dict(assignment={1: {"slot": 0}}),
            "different rounds": dict(assignment={1: {"round": 4}}),
            "different roots": dict(assignment={1: {"report_root": "f1" * 32}}),
            "different signatures": dict(assignment={1: {"report_signature": "other"}}),
            "different quotes": dict(assignment={1: {"quotes": ["q1"]}}),
            "different tickets": dict(assignment={1: {"ticket_id": "f2" * 32}}),
            "quote for another request": dict(quote={"request_id": "f3" * 32}),
            "quote for another ticket": dict(quote={"ticket_id": "f4" * 32}),
            "overlapping partitions": dict(quote={"audit_slots": [slot_ranges(0), slot_ranges(0)]}),
            "missing slots": dict(quote={"audit_slots": [slot_ranges(0)]}),
            "bad seed": dict(quote={"audit_seed": "nope"}),
        }
        self.write()
        for name, case in cases.items():
            self.client.assignment_changes = case.get("assignment", {})
            self.client.quote_changes = case.get("quote", {})
            self.errors.clear()
            with self.subTest(name):
                self.assertIsNone(self.handoff.prepare())
                self.assertEqual(self.errors, ["The paired audit handoff is unavailable"])

    def test_bad_request_files_are_reported(self):
        path = self.state / "audit-handoff.json"
        bodies = {
            "too large": b" " * 4097,
            "not json": b"{",
            "not an object": b"[]",
            "other testnet": json.dumps(dict(schema="PGN_LOCAL_AUDIT_HANDOFF_V1", genesis="12" * 32,
                                             request_id=REQUEST, range="5")).encode(),
            "other schema": json.dumps(dict(schema="X", genesis=GENESIS, request_id=REQUEST, range="5")).encode(),
            "extra key": json.dumps(dict(schema="PGN_LOCAL_AUDIT_HANDOFF_V1", genesis=GENESIS, request_id=REQUEST,
                                         range="5", x=1)).encode(),
            "bad request": json.dumps(dict(schema="PGN_LOCAL_AUDIT_HANDOFF_V1", genesis=GENESIS,
                                           request_id="zz", range="5")).encode(),
            "range as number": json.dumps(dict(schema="PGN_LOCAL_AUDIT_HANDOFF_V1", genesis=GENESIS,
                                               request_id=REQUEST, range=5)).encode(),
            "range too large": json.dumps(dict(schema="PGN_LOCAL_AUDIT_HANDOFF_V1", genesis=GENESIS,
                                               request_id=REQUEST, range=str(1 << 64))).encode(),
        }
        for name, body in bodies.items():
            path.write_bytes(body)
            self.errors.clear()
            with self.subTest(name):
                self.assertIsNone(self.handoff.prepare())
                self.assertEqual(len(self.errors), 1)
        self.assertEqual([c for c in self.client.calls if c[0] == "work"], [])

    def test_a_lost_gateway_is_reported_not_raised(self):
        self.write()
        self.client.fail = WorkConnectionError("down")
        self.assertIsNone(self.handoff.prepare())
        self.assertEqual(len(self.errors), 1)

    def test_prepare_until_stops_when_cancelled(self):
        self.assertIsNone(self.handoff.prepare_until(lambda: True))
        self.write()
        self.assertIsNotNone(self.handoff.prepare_until(lambda: False))


class Compute(Case):
    def prepared(self):
        self.write()
        prepared = self.handoff.prepare()
        self.assertIsNotNone(prepared)
        return prepared

    def test_both_slots_run_and_a_receipt_is_written(self):
        prepared = self.prepared()
        self.handoff.compute(prepared)
        self.assertEqual(self.errors, [])
        self.assertEqual([label for label, _ in self.runs],
                         ["Light Miner calculating an assigned paired audit"] * 2)
        result = json.loads(self.receipt().read_text(encoding="utf-8"))
        self.assertEqual((result["schema"], result["genesis"], result["head"], result["request_id"],
                          result["audit_seed"], result["report_root"]),
                         ("PGN_LOCAL_AUDIT_HANDOFF_RESULT_V1", GENESIS, HEAD, REQUEST, SEED, ROOT))
        self.assertEqual([s["indices"] for s in result["slots"]], [list(range(0, 10, 2)), list(range(1, 10, 2))])
        self.assertEqual([s["tickets"] for s in result["slots"]], [tickets for _, tickets in self.runs])
        # Nothing signed, nothing sent.
        self.assertEqual([c[0] for c in self.client.calls], ["ticket", "ticket", "work"])

    def test_a_request_replaced_meanwhile_is_not_run(self):
        prepared = self.prepared()
        self.write(range="6")
        self.handoff.compute(prepared)
        self.assertEqual((self.runs, self.errors, self.receipt().exists()), ([], [], False))

    def test_a_request_withdrawn_meanwhile_is_not_run(self):
        prepared = self.prepared()
        (self.state / "audit-handoff.json").unlink()
        self.handoff.compute(prepared)
        self.assertEqual((self.runs, self.errors, self.receipt().exists()), ([], [], False))

    def test_an_engine_failure_leaves_no_receipt(self):
        prepared = self.prepared()

        def broken(jobs, label):
            raise CalledProcessError(3, "engine")

        self.run_jobs = broken
        self.handoff.compute(prepared)
        self.assertEqual(self.errors, ["The paired audit failed validation. The search can continue."])
        self.assertFalse(self.receipt().exists())

    def test_wrong_engine_reports_leave_no_receipt(self):
        prepared = self.prepared()
        wrongs = {
            "missing one": lambda jobs: [report_for(job) for job in jobs][:4],
            "paused": lambda jobs: [dict(report_for(job), state="PAUSED") for job in jobs],
            "other ticket": lambda jobs: [report_for(dict(job, ticket_id="f5" * 32)) for job in jobs],
            "short counts": lambda jobs: [report_for(job, counts=["1"] * 99) for job in jobs],
            "altered body": lambda jobs: [dict(r, body=dict(r["body"], counts=["2"] * 100))
                                          for r in (report_for(job) for job in jobs)],
        }
        for name, make in wrongs.items():
            self.run_jobs = lambda jobs, label, make=make: make(jobs)
            self.errors.clear()
            with self.subTest(name):
                self.handoff.compute(prepared)
                self.assertEqual(len(self.errors), 1)
                self.assertFalse(self.receipt().exists())


if __name__ == "__main__":
    unittest.main()
