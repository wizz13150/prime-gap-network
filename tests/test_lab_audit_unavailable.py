"""Normal audit_work with a distinct second lab signer and real journal transitions.
Only the RPC, ledger and compute endpoints are inert. No thread or service starts.
"""
import json
from pathlib import Path
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from test_mining_flow_cycle import ROOT, MiningFlow, NetworkLane
from horizon_audit_batch import LEGACY_AUDIT_USAGE
from horizon_core_rpc import CoreRpcError


class Worker:
    def address(self, create=False):
        return "fixture-auditor"

    def ledger(self, *args, **kwargs):
        raise AssertionError("A refusal must not reach the ledger")


class LabAuditAvailability(unittest.TestCase):
    def setUp(self):
        work = json.loads((ROOT / "tests/fixtures/network/issued-work.json").read_bytes())
        work["ticket_number"] = str((int(work["start"]) - 150000000000000000000)//200000000000000 + 1)
        self.work = work
        self.request = work["request_id"]
        self.actors = ["tpgn" + c*30 for c in "AB"]
        self.scripts = {name: "0014" + str(i)*40 for i, name in enumerate(self.actors, 2)}
        worker = self.worker = Worker()
        worker.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        profile = worker.root / "controlled-lab-actors.json"
        profile.write_text(json.dumps(dict(schema="PGN_CONTROLLED_LAB_AUDIT_ACTORS_V1",
            scope="controlled-testnet-laboratory", genesis=work["genesis"],
            independent_economic_auditors=False, actors=self.actors)), encoding="utf-8")
        worker.args = SimpleNamespace(genesis=work["genesis"], piece_limit=64000000000000,
                                    controlled_lab_audit_actors=profile, pilot_coordination=True)
        worker.rpc = SimpleNamespace(call=self.call)
        worker.network_lock = NetworkLane()
        worker.running = threading.Event()
        worker.running.set()
        worker.quitting = threading.Event()
        worker.sequence = 0
        worker.audits = SimpleNamespace(presentation=None, reveal_owner_reports=lambda:None,
                                       reveal_committed=lambda:None)
        worker.source = SimpleNamespace()
        self.requests = []
        self.reason = "no_eligible_independent_work"
        self.flow = MiningFlow(worker)
        self.addCleanup(self.flow.cycles.close)
        self.assertEqual([x.worker.address() for x in self.flow.audit_lanes], self.actors)
        self.flow.cycles.prepare(work)
        self.flow.cycles.attach(self.request, 0, dict(stage="assigned", request="b"*64, slot=0, attempt=0))
        self.flow.cycles.published(self.request, 0, "b"*64, 0, 0, "c"*64)

    def call(self, method, args=None, wallet=False):
        if method == "getblockchaininfo":
            return {"chain":"test"}
        if method == "getaddressinfo":
            return dict(ismine=args[0] in self.scripts, scriptPubKey=self.scripts[args[0]])
        if method == "getpgnworkdutystatus":
            return dict(schema="PGN_NATIVE_WORK_DUTY_STATUS_V1", genesis=self.work["genesis"], enforced=False)
        if method != "getpgnauditevent" or args[0] != "assign":
            self.fail(f"Unexpected RPC {method}")
        if len(args) > 7:
            raise CoreRpcError(-1, LEGACY_AUDIT_USAGE)
        self.requests.append(args[1])
        return dict(available=False, reason=self.reason, unavailable_reason=self.reason,
                    actor=self.scripts[args[1]], parent="d"*64, genesis=self.work["genesis"])

    def turn(self, position):
        # End after one real iteration. Shutdown happens after audit_work handles
        # the availability response. The normal networking lock must be free here.
        lane = self.flow.audit_lanes[position]
        waits = []
        def stop(timeout=None):
            waits.append(timeout)
            self.worker.quitting.set()
            return True
        self.worker.quitting.clear()
        with patch.object(self.flow.gpu.condition, "wait", stop), \
             patch.object(self.worker.quitting, "wait", stop):
            self.flow.audit_work(lane, position)
        self.assertEqual(waits, [0.1], getattr(self.worker, "network_notice", ""))
        self.assertIsNone(lane.last_error)

    def test_second_actor_absence_is_observed_before_first_actor_can_request_more(self):
        self.turn(0)
        self.assertEqual(self.requests, [])
        self.assertFalse(self.flow.cycles.may_search(self.request))
        self.turn(1)
        self.assertEqual(self.requests, [self.actors[1]])
        tasks = self.flow.cycles.snapshot(self.request)["audits"]
        self.assertEqual(tasks[0]["stage"], "committed")
        self.assertEqual(tasks[1], dict(stage="unavailable", anchor="d"*64, reason=self.reason))
        self.assertTrue(self.flow.cycles.may_search(self.request))
        self.turn(0)
        self.assertEqual(self.requests, [self.actors[1], self.actors[0]])
        self.assertEqual(self.flow.cycles.snapshot(self.request)["audits"], tasks)

    def test_denied_permission_is_not_an_empty_pool_and_can_recover(self):
        self.reason = "audit_permission_disabled"
        self.turn(1)
        denied = self.flow.cycles.snapshot(self.request)
        self.assertIn(self.reason, denied["hold"])
        self.assertIsNone(denied["audits"][1])
        self.assertFalse(self.flow.cycles.may_search(self.request))
        self.reason = "no_eligible_independent_work"
        self.turn(1)
        self.assertEqual(self.requests, [self.actors[1]]*2)
        self.assertTrue(self.flow.cycles.may_search(self.request))


if __name__ == "__main__":
    unittest.main()
