"""AQ1. Two in-memory peers with separate SQLite files. No service, threads, sockets, Core or wallet."""
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import audit_payments as pay
import gold_gateway_server as gateway
from gold_ticket_plan import GoldTicketPlan
import planned_gold_settlement as gold
from incident_gold_publications import COIN
from test_audit_payment_votes_reach_peer import GENESIS, signature

ACTORS = ("0014" + "11"*20, "0014" + "22"*20)
POT = 375 * COIN
CREDITS = [(f"{n:064x}", i, actor) for n in (62, 63) for i, actor in enumerate(ACTORS)]


class AutomaticPayment(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(TemporaryDirectory()))
        self.plan = GoldTicketPlan(0, 100, 200, ACTORS).encode().hex()
        self.blocks = {95: "95"*32}
        self.templates, self.paid, self.submissions = {}, [], []
        self.ready, self.link, self.clock = False, False, 0
        self.enterContext(patch.object(pay, "monotonic", lambda: self.clock))
        self.split = False
        self.assertFalse(pay.rules_for(GENESIS).ledger_audit_pay)

    def head(self):
        height = max(self.blocks)
        return dict(ready=self.ready, genesis=GENESIS, head_hash=self.blocks[height], head_height=height)

    def rpc(self, actor, method, args):
        head = self.head()
        tip, height = head["head_hash"], head["head_height"]
        if method == "getbestblockhash":
            return tip
        if method == "getpgnauditpaymentstate":
            self.assertEqual(args, [tip, 0, 1000])
            rows = [] if self.paid else list(CREDITS)
            if self.split and actor == ACTORS[1]:
                rows[-1] = (rows[-1][0], 1, "0014" + "33"*20)
            return dict(schema="PGN_NATIVE_AUDIT_PAYMENT_STATE_V1", genesis=GENESIS, parent=tip,
                        pot_atomic=str(0 if self.paid else POT), total_credits=len(rows), credits=rows,
                        cutoff_golds=95, next_output=0, active_root="", page_outputs=100)
        if method == "getpgngoldticketplan":
            self.assertEqual(args, [tip])
            return dict(head_hash=tip, plan=self.plan)
        if method == "getpgnscientificwork":
            return dict(schema="PGN_NATIVE_SCIENTIFIC_WORK1", parent=tip, accepted=False,
                        height=height+1, genesis=GENESIS, request_id=args[0], report_root=args[1],
                        gold_candidate=args[5])
        if method == "getpgnscientifictemplate":
            digest = sha256((tip + args[0]).encode()).hexdigest()
            self.assertNotIn(digest, self.templates)
            self.templates[digest] = args[11] if len(args) > 11 else None
            return dict(parent=tip, height=height+1, work_verified=True, accepted=False, hash=digest, block=digest)
        if method == "submitblock":
            block, = args
            self.assertNotIn(block, self.submissions)
            self.submissions.append(block)
            self.blocks[height + 1] = block
            payout = self.templates[block]
            if payout:
                self.paid.append((height + 1, payout))
            return None
        if method == "getblockhash":
            return self.blocks[args[0]]
        self.fail(method)

    def check_head(self, tip, description):
        if tip != self.head()["head_hash"]:
            raise gold.HeadChanged(description)
        return self.head()

    def boot(self):
        # Exercise the real startup wiring while capturing callbacks instead of starting any service.
        self.nodes, self.tasks = {}, {}
        for index, actor in enumerate(ACTORS):
            folder = self.root / str(index)
            folder.mkdir(exist_ok=True)
            signer = SimpleNamespace(script=actor, sign=signature,
                                     verify=lambda actor, vote, msg: signature(actor, msg) == vote)
            node = self.nodes[actor] = SimpleNamespace(
                genesis=GENESIS, ticket_assignments=object(), work_signer=signer, archive_free_gold=True,
                _head=self.head, _ready_head=self.check_head,
                _call=lambda method, args, actor=actor: self.rpc(actor, method, args))
            node.gold_settlement = gold.PlannedGoldSettlement(node, str(folder / "publications.sqlite"))
            stub = object.__new__(gateway.GoldGatewayServer)
            stub.gateway, stub.neighbour_relay, stub.relay = node, False, None

            def thread(*, target, args, name, daemon):
                def capture():
                    if name == "gold-audit-payments":
                        self.assertEqual(target.__func__, pay.AuditPayments.run)
                        self.assertIs(node.audit_payment_votes.__self__, target.__self__)
                        self.tasks[actor] = target
                return SimpleNamespace(start=capture, join=lambda **kw: None)

            with patch.object(gateway, "Thread", side_effect=thread), \
                    patch.object(gateway._PooledTlsServer, "serve_forever", return_value=None), \
                    patch.object(pay, "entry_gateways", return_value=None):
                stub.serve_forever()
            other = ACTORS[1-index]
            self.tasks[actor].__self__.peers = lambda other=other: (
                [self.nodes[other].audit_payment_votes] if self.link else [])
        self.assertEqual(set(self.tasks), set(ACTORS))

    def advance(self):
        self.clock += pay.MAX_RETRY_SECONDS * 2
        for task in self.tasks.values():
            # One normal iteration of the real automatic loop.
            times = iter((False, True))
            task(SimpleNamespace(wait=lambda seconds: next(times)))

    def payload(self, actor, number):
        node = self.nodes[actor]
        request = f"{number:064x}"
        root = sha256(bytes.fromhex(request)).hexdigest()
        body = dict(head_hash=self.head()["head_hash"], request_id=request, commitment=root)
        terms = node.gold_settlement.prepare_compact(dict(body, scientific_root=root,
            gold_candidate=dict(lower_prime="150369541790214236881", gap="1288")))
        self.assertEqual(terms["work"]["height"], max(self.blocks)+1)
        evidence = gold.AUDITED_GOLD_BLOCK + gold._id(request) + bytes.fromhex(root)
        proof = (b"\x6a" + gold.push(b"PGNPROOF-UNAPPROVED-1") + gold.push(evidence)).hex()
        return dict(body, proof=proof)

    def exercise(self, source, partner):
        self.boot()
        self.ready = True
        self.advance()
        for task in self.tasks.values():
            self.assertFalse(task.__self__.path.exists())
            self.assertEqual(len(task.__self__.round.votes), 1)
        # Reconstruct both issuers with debt still outstanding. No helper stages the payout.
        self.boot()
        self.link = True
        self.advance()
        self.advance()
        files = [task.__self__.path for task in self.tasks.values()]
        first, second = [path.read_bytes() for path in files]
        self.assertEqual(first, second)
        record = json.loads(first)
        self.assertEqual((record["genesis"], record["parent"]), (GENESIS, self.blocks[95]))
        self.assertEqual({row["script"]: int(row["amount_atomic"]) for row in record["payout"]["payments"]},
                         {actor: POT // 2 for actor in ACTORS})
        self.assertEqual(len(record["payout"]["payments"]), 2)
        for task in self.tasks.values():
            current = task.__self__.round
            self.assertEqual(set(current.votes), set(ACTORS))
            self.assertTrue(current.staged)
            for actor in ACTORS:
                self.assertEqual(current.votes[actor], signature(actor, current.challenge(actor)))
        body = self.payload(source, 96)
        receipt = self.nodes[source].gold_settlement.submit(body)
        self.assertEqual((receipt["height"], receipt["accepted"]), (96, True))
        self.assertEqual(self.paid, [(96, record["payout"])])
        self.boot()
        self.advance()
        self.assertTrue(all(task.__self__.round.proposal is None for task in self.tasks.values()))
        self.assertEqual(self.nodes[source].gold_settlement.submit(body)["block"], receipt["block"])
        self.assertEqual(len(self.submissions), 1)
        self.assertEqual(files[1].read_bytes(), second)
        # The other issuer still has the old file, but cannot attach it on another parent.
        another = self.nodes[partner].gold_settlement.submit(self.payload(partner, 97))
        self.assertEqual(another["height"], 97)
        self.assertIsNone(self.templates[another["block"]])
        self.assertEqual(self.paid, [(96, record["payout"])])
        self.assertEqual(len(self.submissions), 2)

    def test_first_publisher_then_both_restart(self):
        self.exercise(*ACTORS)

    def test_second_publisher_then_both_restart(self):
        self.exercise(*reversed(ACTORS))

    def test_disagreeing_credit_stops_votes_until_recomputed(self):
        self.ready = self.link = self.split = True
        self.boot()
        self.advance()
        self.advance()
        for task in self.tasks.values():
            self.assertFalse(task.__self__.path.exists())
            self.assertFalse(task.__self__.round.complete)
        self.assertEqual(self.paid, [])
        self.split = False
        self.boot()
        self.advance()
        self.advance()
        self.assertTrue(all(task.__self__.round.staged for task in self.tasks.values()))
