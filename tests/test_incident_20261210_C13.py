"""C13 — the first Gold was in this gateway's own batch on genesis 093328ec."""
import json
import sqlite3
from threading import Lock
import unittest
from unittest.mock import patch

import test_gold_before_stage as f
import test_ticket_audit_confirmed as history
from report_commitment import digest
from gold_audit_proof import GoldReport
from planned_gold_settlement import PlannedGoldSettlement
from incident_gold_publications import COIN
from incident_gold_native import observations
from planned_work_gateway import PlannedWorkGateway
from gold_ticket_plan import PLAN_HEADER


class C13(unittest.TestCase):
    setUp = f.GoldBeforeStage.setUp

    def test_thirteen_after_first_with_own_batch_and_restart(self):
        genesis = history.Gateway.genesis
        work = dict(self.work, genesis=genesis)
        request, owner = work["request_id"], work["miner_script"]
        self.client.genesis = genesis
        root = "33" * 32
        report = GoldReport(genesis, request, 2, 0, owner, "22" * 32, root)
        report_id = report.identity[::-1].hex()
        first_block = "71" * 32
        tip = dict(head_hash="72" * 32, head_height=72, ready=True)
        reference = [
            dict(lower_prime=str(int(work["start"]) + 1 + 5000*i), gap=1700 + 2*i,
                 upper_prime=str(int(work["start"]) + 1 + 5000*i + 1700 + 2*i))
            for i in range(14)]
        self.computed["body"]["best"] = reference
        self.computed["sha256"] = digest(self.computed["body"])
        sealed = f.seal_report(self.computed, work, nonce="11" * 32)
        target = dict(numerator=work["target_numerator"], denominator=work["target_denominator"])
        self.miner._retain_gold_followups(work, sealed, target, root, root, None, None)
        first = reference[0]
        self.builder.side_effect = lambda builder, work, computed, lower: dict(
            lower_prime=lower, details_root=root)
        self.client.status.side_effect = lambda: tip.copy()

        enabled, other = observations()["followups"]
        self.assertEqual((enabled, other), (1, 0))

        def call(op, args):
            if op == "getpgngoldticketplan":
                script = bytes.fromhex(owner)
                plan = PLAN_HEADER.pack(0, 100, 200) + bytes([1, len(script)]) + script
                return dict(head_hash=tip["head_hash"], anchor=genesis, anchor_height=0,
                            plan=plan.hex(), gold_followups=bool(enabled))
            if op == "getblockhash":
                self.assertEqual(args, [71])
                return first_block
            if op == "getpgngoldauditseed":
                return "ea" * 32
            if op == "getpgnauditstate":
                return [dict(request_id=request, details_root=root, audited=True,
                             jobs=[dict(slot=i, state="passed", passed_height=71) for i in range(2)])]
            if op == "getpgnworkview":
                self.assertEqual(args, ["audits", 0, 1, request])
                view = history.ticket_view(
                    audit=dict(request_id=request, report_kind="gold", ticket_request=None, details_root=root,
                               certified_report=report_id, certified_owner=owner, settlement_block=first_block),
                    report=dict(request_id=request, gold=True, ticket_request=None,
                                miner_script=owner, block=first_block,
                                commitment_block=first_block, report_root=report_id))
                return dict(view, request_id=request, state=dict(bestblockhash=tip["head_hash"]))
            raise AssertionError(op)

        gateway = object.__new__(PlannedWorkGateway)
        gateway.genesis = genesis
        gateway.archive_free_gold = True
        gateway._call = call
        gateway._ready_head = lambda *_: tip.copy()
        gateway._gold_plan_cache, gateway._gold_plan_refresh = None, Lock()
        db_id = "file:m15-c13?mode=memory&cache=shared"
        connect = sqlite3.connect
        keeper = connect(db_id, uri=True)
        self.addCleanup(keeper.close)
        self.assertEqual(keeper.execute("pragma database_list").fetchone()[2], "")
        self.enterContext(patch.object(sqlite3, "connect", lambda path: connect(path, uri=True)))
        batches = PlannedGoldSettlement(gateway, db_id).batches
        with keeper:
            keeper.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                           (genesis, request, genesis, "02", 0, owner, "22" * 32, root, genesis, "s"))
            keeper.execute("INSERT INTO compact_gold_batches VALUES (?,?,?,?,?,?)",
                           (genesis, genesis, request, "dd" * 32, first_block, 71))
            keeper.execute("INSERT INTO compact_gold_batch_members VALUES (?,?,?,?,?,?,?)",
                           (genesis, genesis, request, request, 0, "[]", "s"))

        def settled(parent, req, script):
            result = batches.inclusion(dict(head_hash=parent, request_id=req))
            self.assertEqual(result["inclusion"]["block"], first_block)
            self.assertEqual(result["inclusion"]["owner"], script)
            self.assertIsNotNone(result["confirmed_report"])
            return result["confirmed_report"]

        def key(row):
            return row["lower_prime"], int(row["gap"])

        paid = {key(first): first_block}
        def quote(parent, req, **scope):
            candidate = scope["gold_candidate"]
            contract = dict(target_numerator="26", target_denominator="1",
                            report_root=root, height=tip["head_height"] + 1)
            if key(candidate) in paid:
                contract["claimed_gold_block"] = paid[key(candidate)]
            return {"work": contract}

        def submit(parent, req, commitment, proof, height, **options):
            data = json.loads((self.root / "gold-pending-publication.json").read_bytes())
            discovery = key(data["gold_candidate"])
            self.assertEqual((req, commitment), (request, root))
            self.assertNotIn(discovery, paid)
            paid[discovery] = block = f"{height:064x}"
            return dict(request_id=req, accepted=True, block=block, winner_atomic=171 * COIN,
                        owner=owner, height=height)

        self.client.settled_compact_report = settled
        self.client.planned_gold_work = quote
        self.client.submit_planned_gold = submit
        for n in range(13):
            if n == 6:
                self.miner = f.cycle.LightTicketCycle(self.client, actor="miner", actor_script=owner,
                                                       sign=lambda challenge: "AQ==", state=self.root)
                batches = PlannedGoldSettlement(gateway, db_id).batches
            self.client.gold_followup_head = tip["head_hash"]
            receipt = self.miner.publish_audited_gold_followup("native")
            self.assertTrue(receipt["accepted"])
            tip.update(head_height=receipt["height"], head_hash=receipt["block"])
        self.client.gold_followup_head = tip["head_hash"]
        self.assertIsNone(self.miner.publish_audited_gold_followup("native"))
        self.assertCountEqual(paid, [key(row) for row in reference])
        self.assertEqual(len(set(paid.values())), 14)
        for row in reference[1:]:
            path = self.folder / "gold-confirmations" / f'{row["lower_prime"]}-{row["gap"]}.json'
            saved = json.loads(path.read_bytes())
            self.assertEqual((saved["block"], saved["winner_atomic"], saved["owner"]),
                             (paid[key(row)], 171 * COIN, owner))
