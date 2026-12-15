"""D41 · Le gagnant B fait entrer le rapport de A. La preuve reçue doit conserver son Gold."""
import sqlite3
import unittest
from pathlib import Path
from unittest.mock import patch

import test_expired_self_reports as f
import test_compact_gold_expired_rebind as publication
from gold_publication import AUDITED_GOLD_BLOCK
from horizon_gold_proof import push
from light_work_client import LightWorkClient, WorkServiceUnavailable
from relay_gold import PlacedBatchKind


class D41(unittest.TestCase):
    # Reuse M11's URI-backed store plus a distinct in-memory database for the winner.
    restart = f.Expiry.restart
    payload = f.Expiry.payload

    def setUp(self):
        f.Expiry.setUp(self)
        source = "file:m15-winning-peer?mode=memory&cache=shared"
        peer_db = sqlite3.connect(source)
        self.addCleanup(peer_db.close)
        self.assertEqual(peer_db.execute("PRAGMA database_list").fetchone()[2], "")
        winner = f.Gateway(source, lambda: self.now)
        claimant, carrier = f.reservation(26), f.reservation(59, f.BOB)
        winning_store = winner.gold_settlement
        for piece in (claimant, carrier):
            self.assertTrue(winning_store.stage_report(self.payload(piece))["report_staged"])
        self.assertFalse(self.settlement.stage_report(self.payload(claimant))["report_included"])
        batches = winning_store.batches
        first, second = [batches.prepare(dict(head_hash=f.PARENT, request_id=row.request))
                         for row in (claimant, carrier)]
        self.assertEqual(first["commitment"], second["commitment"])
        self.assertNotEqual(first["position"], second["position"])
        with peer_db:
            batches.accept(peer_db, (f.CHAIN, f.PARENT, carrier.request), first["commitment"], f.BLOCK, 22)
        for g in (self.g, winner):
            self.move(g, f.BLOCK)
            g.roots[f.BLOCK] = first["commitment"]
        packet, = PlacedBatchKind(winner).pieces()
        receiver = PlacedBatchKind(self.g)
        self.assertIs(receiver.verify(packet), True)
        receiver.deliver(packet)
        position = self.settlement.batches.report_place(claimant.request, f.ALICE, 22)
        self.assertEqual((position['block'], position['path']), (f.BLOCK, first['path']))
        self.assertEqual(self.db.execute("SELECT count(*) FROM compact_gold_batches").fetchone()[0], 0)
        self.assertEqual(self.db.execute("SELECT count(*) FROM compact_gold_reports").fetchone()[0], 1)
        self.observed = self.settlement.stage_report(self.payload(claimant))

    @staticmethod
    def move(g, block):
        g.tip = block
        previous = g._call
        def read(op, args):
            if op == "getblockheader" and args[0] in (f.BLOCK, f.FORK):
                return dict(hash=args[0], height=22, previousblockhash=f.PARENT,
                            confirmations=1 if g.tip == args[0] else -1)
            return previous(op, args)
        g._call = read

    def test_defaut_ouvert_preuve_du_pair_sans_reprise_du_gold(self):
        # The verified commitment must be used instead of staging A a second time.
        self.assertEqual((self.observed['report_included'], self.observed.get('initial_gold_retry')),
                         (True, True), 'D41 · preuve vérifiée, reprise du premier Gold absente')
        # A plain replay, including after a restart, must not re-enrol A in
        # the ordinary members of the next winner's batch.
        self.restart()
        self.move(self.g, f.BLOCK)
        self.stage(f.reservation(70, f.BOB))
        other = self.batch(f.reservation(70, f.BOB))
        self.assertEqual(other["path"], [])
        claimed = self.batch(f.reservation(26))
        self.assertNotEqual(other["commitment"], claimed["commitment"])
        self.assertEqual(self.db.execute("SELECT COUNT(*) FROM compact_gold_reports").fetchone()[0], 2)

    def batch(self, piece):
        return self.settlement.batches.prepare(dict(head_hash=self.g.tip, request_id=piece.request))

    stage = f.Expiry.stage

    def test_expired_member_keeps_its_inclusion_but_cannot_restart_a_claim(self):
        self.now += f.HOUR
        item = self.settlement.stage_report(self.payload(f.reservation(26)))
        self.assertTrue(item["report_included"])
        self.assertFalse(item.get("initial_gold_retry"))
        with self.assertRaises(f.InvalidScope):
            self.batch(f.reservation(26))

    def test_disconnected_peer_block_requires_normal_staging_again(self):
        self.move(self.g, f.FORK)
        item = self.settlement.stage_report(self.payload(f.reservation(26)))
        self.assertFalse(item["report_included"])
        self.assertFalse(item.get("initial_gold_retry"))
        self.assertEqual(self.batch(f.reservation(26))["head_hash"], f.FORK)


class FirstGold(unittest.TestCase):
    """Worker, client, SQLite, quote, admission and receipt. No network or native processes."""

    def setUp(self):
        fixture = publication.RetainedReport()
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        self.worker, self.alice, self.store = fixture.pub, fixture.win, fixture.f
        self.store.now = self.alice.deadline - f.HOUR
        self.gateway = gateway = self.store.g
        self.settlement = settlement = self.store.settlement
        self.paid = "cc" * 32
        self.submissions = []
        self.reserved = None
        self.blocked = True
        self.quotes = []
        self.science = self.worker.client.planned_gold_work.return_value["work"]["report_root"]
        proof = AUDITED_GOLD_BLOCK + f._id(self.alice.request)
        publication.gold.gold_publication.assemble.return_value = (
            b"\x6a" + push(b"PGNPROOF-UNAPPROVED-1") + push(proof)).hex()
        self.branch = f.BLOCK
        self.heights = {f.PARENT: 21, f.BLOCK: 22, f.FORK: 22, self.paid: 23}
        self.native = gateway._call
        gateway._call = self.rpc
        gateway._head = lambda: dict(ready=True, genesis=f.CHAIN, head_hash=gateway.tip,
                                     head_height=self.heights[gateway.tip])
        work = gateway.planned_work

        def assigned(payload):
            result = work(payload)
            result["work"]["anchor"] = f.ANCHOR
            return result
        gateway.planned_work = assigned

        class InProcess(LightWorkClient):
            def __init__(self):
                self.genesis = f.CHAIN
                self._owned_work = self._door_tickets = self._preferred = None

            def status(self):
                self._gold_followup_heads = {None: gateway.tip}
                return gateway._head()

            def _exchange(self, method, route, schema, payload=None):
                if route == "/v1/planned-gold-submit":
                    # The simulation has no local payment file.
                    with patch.object(Path, "open", side_effect=FileNotFoundError):
                        return settlement.submit(payload)
                return {"/v1/planned-report": settlement.stage_report,
                        "/v1/planned-gold-batch": settlement.batches.prepare,
                        "/v1/planned-gold-work": settlement.prepare}[route](payload)

        self.worker.miner.client = InProcess()

    def publish(self):
        p = self.worker
        return p.miner.publish_compact(f.ANCHOR, 0, p.work, p.sealed["report_root"], builder="offline")

    def rpc(self, op, args):
        g = self.gateway
        if op == "getblockhash":
            return {22: self.branch, 23: self.paid}[args[0]]
        if op == "getblockheader":
            orphan = self.heights[args[0]] == 22 and args[0] != self.branch
            return dict(height=self.heights[args[0]], confirmations=-1 if orphan else 1)
        if op == "getpgngoldticketplan" and len(args) == 6:
            self.assertEqual(g.tip, self.paid)
            return dict(head_hash=g.tip, self_admitted=[])
        if op == "getpgnscientificwork":
            request, root, _, claim, batch, candidate = args
            self.assertEqual((request, root, candidate), (self.alice.request, self.science, self.worker.candidate))
            self.quotes.append(g.tip)
            if self.blocked:
                raise WorkServiceUnavailable("Core unavailable before the first claim")
            self.assertEqual(g.tip, self.branch)
            self.claim, self.batch = claim, batch
            result = dict(schema="PGN_NATIVE_SCIENTIFIC_WORK1", parent=g.tip, height=23,
                          request_id=request, genesis=f.CHAIN, accepted=False,
                          report_root=root, gold_candidate=candidate, target_numerator="26", target_denominator="1")
            if self.reserved:
                result["claimed_gold_block"] = self.reserved
            return result
        if op == "getpgnscientifictemplate":
            self.assertEqual(args[4:6], [self.claim, self.batch])
            return dict(work_verified=True, accepted=False, parent=g.tip, height=23,
                        hash=self.paid, block="aabb")
        if op == "submitblock":
            self.assertEqual(args, ["aabb"])
            self.submissions.append(g.tip)
            g.roots[self.paid] = self.batch
            g.tip = self.paid
            g.window.remove(self.alice.range)
            return None
        return self.native(op, args)

    def placed_by_other_winner(self):
        # Alice freezes the batch first. The same snapshot also lets Bob
        # win, so compact_gold_batches.winner is not proof of Alice's reward.
        bob = self.store.stage(f.reservation(1466, f.BOB))
        with self.assertRaises(WorkServiceUnavailable):
            self.publish()
        root = self.store.batch(bob)
        with self.store.db:
            self.settlement.batches.accept(self.store.db, (f.CHAIN, f.PARENT, bob.request), root, f.BLOCK, 22)
        self.gateway.tip = f.BLOCK
        self.gateway.roots[f.BLOCK] = root
        self.gateway.window.remove(bob.range)
        self.assertTrue(self.settlement.batches.has_canonical(self.alice.request, self.gateway._head()))
        self.blocked = False

    def test_first_claim_after_a_blocked_quote_then_another_winner_paid_once(self):
        self.placed_by_other_winner()
        result = self.publish()
        self.assertTrue(result["accepted"])
        self.assertEqual(result["block"], self.paid)
        self.assertTrue(self.publish()["report_included"])
        self.assertEqual(self.quotes, [f.PARENT, f.BLOCK])
        self.assertEqual(self.submissions, [f.BLOCK])

    def test_exact_gap_already_claimed_stops_before_submission(self):
        self.placed_by_other_winner()
        self.reserved = "dd" * 32
        self.assertEqual(self.publish()["claimed_gold_block"], self.reserved)
        self.assertEqual(self.submissions, [])

    def test_removed_gap_can_progress_on_a_replacement_branch_only(self):
        self.placed_by_other_winner()
        self.reserved = f.BLOCK
        self.assertEqual(self.publish()["claimed_gold_block"], self.reserved)
        self.assertEqual(self.submissions, [])
        self.reserved = None
        self.branch = self.gateway.tip = f.FORK
        self.assertEqual(self.publish()["parent"], f.FORK)
        self.assertTrue(self.publish()["report_included"])
        self.assertEqual(self.submissions, [f.FORK])
