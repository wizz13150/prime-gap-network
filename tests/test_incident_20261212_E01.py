"""E01. Reconstruct the ticket prefix on D11, then use an isolated synthetic Gold after H87."""
from contextlib import closing
from hashlib import sha256
import json
from pathlib import Path
import sqlite3
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import Mock, patch

import test_expired_self_reports as exp
from test_gold_production_cycle import CountProof
from incident_gold_d11 import BLOCKS, GENESIS, HEADERS, stamp
from incident_gold_refus import assignment, engine
import light_ticket_cycle as cycle
from light_work_client import LightWorkClient
from report_commitment import digest
from gold_publication import SCIENCE_BLOCK, push
from ticket_intent import _id


class ColdResume(unittest.TestCase):
    def setUp(self):
        self.base = Path(self.enterContext(TemporaryDirectory()))
        self.assertEqual(exp.CHAIN, GENESIS)
        self.enterContext(patch.object(exp, "ANCHOR", GENESIS))
        for height in range(84, 88):
            self.assertEqual(HEADERS[height][4:36][::-1].hex(), BLOCKS[height - 1])
        self.assertEqual(stamp(87) - stamp(84), 8753)
        self.assertGreater(stamp(87) - stamp(84), exp.HOUR)
        self.now = stamp(87)
        self.enterContext(patch.object(cycle, "time", lambda: self.now))
        self.lease = exp.reservation(344, issued=self.now)
        self.a = dict(assignment(GENESIS, 344), assigned_ticket=self.lease.lease_wire(), issued_round=0)
        self.assertEqual(self.lease.ticket_hex(), self.a["ticket"])
        self.assertTrue(self.lease.ticket_hex().startswith("09dbc7e4"))
        self.assertEqual(self.lease.request, self.a["request_id"])
        self.assertEqual(int.from_bytes(HEADERS[87][76:80], "little"), 55 * 65536 // 2)
        self.native = Mock(side_effect=self.calculate)
        self.proof = CountProof()
        self.enterContext(patch.object(cycle.EarlyGoldCountProof, "create", return_value=self.proof))
        self.builder = self.enterContext(patch.object(cycle, "build",
            side_effect=lambda helper, work, body, lower: dict(details_root="ab"*32, lower_prime=lower)))
        script = b"\x6a" + push(b"PGNPROOF-UNAPPROVED-1") + push(SCIENCE_BLOCK + _id(self.lease.request))
        self.enterContext(patch.object(cycle, "sign_publication", return_value=script.hex()))

    def calculate(self, job):
        result = engine(job)
        lower = int(job["start"]) + 1
        # A controlled eligible pair, not evidence that the historical ticket won a Gold.
        result["body"]["best"] = [dict(lower_prime=str(lower), gap=1400, upper_prime=str(lower+1400))]
        result["sha256"] = digest(result["body"])
        return result

    def start_copy(self, name):
        self.folder = self.base / name
        self.folder.mkdir()
        self.db = self.folder / "db.sqlite"
        self.tip = BLOCKS[87]
        self.submitted, self.templates, self.staged = [], [], []
        self.pending = self.folder / "gold-pending-publication.json"
        self.receipt = self.folder / "tickets" / self.a["ticket"] / "gold-network-acceptance.json"
        self.reopen()

    def reopen(self):
        self.assertLess(self.now, self.lease.deadline)
        active = self
        node = exp.Gateway(str(self.db), lambda: self.now)
        node.tip = self.tip
        node.window = [344]
        original = node._call
        node._head = lambda: dict(ready=True, genesis=GENESIS, head_hash=self.tip,
                                  head_height=87 + len(self.submitted))
        node.planned_work = lambda payload: dict(node._head(), work=dict(self.a))

        def rpc(method, args):
            if method == "getpgnscientificwork":
                self.assertEqual(args[0], self.lease.request)
                self.assertEqual(args[1], "ab"*32)
                return dict(schema="PGN_NATIVE_SCIENTIFIC_WORK1", report_root=args[1],
                    target_numerator="55", target_denominator="2", parent=self.tip, height=88,
                    genesis=GENESIS, request_id=args[0], accepted=False, gold_candidate=None)
            if method == "getpgnscientifictemplate":
                self.assertEqual(self.tip, BLOCKS[87])
                self.templates.append(args)
                block = sha256(b"synthetic-E01" + bytes.fromhex(self.tip + args[0] + args[5])).hexdigest()
                self.assertNotEqual(block, BLOCKS[88])
                return dict(parent=self.tip, height=88, accepted=False, work_verified=True, block=block, hash=block)
            if method == "submitblock":
                self.assertFalse(self.submitted)
                self.assertTrue(self.pending.is_file())
                self.submitted.append(args[0])
                self.tip = node.tip = args[0]
                if self.cut == "after-submit":
                    raise InterruptedError("second cut after inclusion before local receipt")
                return None
            if method == "getblockheader":
                self.assertEqual(args, [BLOCKS[87]])
                return dict(hash=args[0], height=87, confirmations=1 + len(self.submitted))
            if method == "getblockhash":
                return self.submitted[0] if args[0] == 88 else BLOCKS[args[0]]
            return original(method, args)

        node._call = rpc
        settlement = node.gold_settlement

        class InProcess(LightWorkClient):
            def __init__(self):
                self.genesis = GENESIS
                self._owned_work = self._door_tickets = self._preferred = None
                self._gold_followup_heads = {}

            def status(self):
                return node._head()

            def _exchange(self, method, route, schema, payload=None):
                if route == "/v1/planned-report":
                    active.staged.append(payload)
                return {"/v1/planned-report": settlement.stage_report,
                        "/v1/planned-gold-batch": settlement.batches.prepare,
                        "/v1/planned-gold-work": settlement.prepare,
                        "/v1/planned-gold-submit": settlement.submit}[route](payload)

            def _exchange_with_gateway(self, *exchange):
                return self._exchange(*exchange), None

        self.worker = cycle.LightTicketCycle(InProcess(), actor="offline", actor_script=exp.ALICE,
            sign=lambda msg: exp.sign(exp.ALICE, msg), state=self.folder, observe=self.observe,
            count_proof_helper="offline", verify=lambda who, msg, sig: exp.verify(who, sig, msg))
        self.seal = self.worker._planned_report_path(self.a["ticket"])

    def observe(self, phase, work, root):
        if self.cut == "after-seal" and phase == "computed":
            self.assertTrue(self.seal.exists())
            raise InterruptedError("first cut after seal before staging")

    def visit(self, cut=None):
        self.cut = cut
        work, root = self.worker.compute_planned(self.a, self.native)
        return self.worker.publish_compact(GENESIS, 0, work, root, builder="offline")

    def final_state(self):
        self.assertFalse(self.pending.exists())
        self.assertEqual(len(self.templates), 1)
        self.assertEqual(len(self.staged), 1)
        self.assertEqual(self.submitted, [self.tip])
        with closing(sqlite3.connect(self.db)) as db:
            rows = db.execute("SELECT request_id,candidate_hash,candidate_height,candidate_block "
                              "FROM genesis_gold_publications").fetchall()
        self.assertEqual(rows, [(self.lease.request, self.tip, 88, None)])
        receipt = json.loads(self.receipt.read_bytes())
        self.assertTrue(receipt["accepted"])
        self.assertEqual(receipt["parent"], BLOCKS[87])
        self.assertEqual(receipt["block"], self.tip)
        return self.receipt.read_bytes(), self.seal.read_bytes(), self.staged, self.templates, self.tip

    def test_two_cuts_match_an_uninterrupted_copy_of_the_same_sealed_work(self):
        self.start_copy("interrupted")
        with self.assertRaisesRegex(InterruptedError, "first cut"):
            self.visit("after-seal")
        sealed = self.seal.read_bytes()
        self.assertEqual(self.staged, [])
        self.assertFalse(self.pending.exists())
        self.now += 1
        self.reopen()
        with self.assertRaisesRegex(InterruptedError, "second cut"):
            self.visit("after-submit")
        self.assertFalse(self.receipt.exists())
        self.assertEqual(self.seal.read_bytes(), sealed)
        intent = json.loads(self.pending.read_bytes())
        self.assertEqual(intent["sealed_report"], json.loads(sealed))
        self.assertEqual(intent["request_id"], self.lease.request)
        self.now += 1
        self.reopen()
        recovered = self.visit()
        self.assertEqual(self.native.call_count, 1)
        self.assertEqual(self.builder.call_count, 1)
        resumed = self.final_state()

        self.start_copy("control")
        self.seal.parent.mkdir(parents=True, exist_ok=True)
        self.seal.write_bytes(sealed)
        self.assertEqual(self.visit(), recovered)
        self.assertEqual(self.final_state(), resumed)
        self.assertEqual(self.native.call_count, 1)
