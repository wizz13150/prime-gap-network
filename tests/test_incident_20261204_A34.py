"""A34. Reopen the signed claim at the retained carrier after a cold restart."""
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import Mock

from incident_audits_anciens import fx, report_for, sign, worker
from compact_audit_dialogue import job_id
from gold_audit_proof import CountCommitment, receipt_batch
from light_gateway import CoreObservationError
from light_ticket_cycle import LightTicketCycle
from light_work_client import LightWorkClient
from planned_gold_settlement import PlannedGoldSettlement
from self_reservations import lane_request
from ticket_intent import _id, _tagged_hash


class SignedAnchor(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(TemporaryDirectory()))
        self.tip = fx.TIP
        self.calls, self.submissions, self.offers, self.receipts = [], [], [], []
        self.native = Mock(side_effect=lambda job: report_for(job, ["100"] * 100))
        self.audits = Mock(side_effect=AssertionError("a signed slot was recomputed"))
        self.next_tip = "bc" * 32
        self.recovered = True
        self.start_worker()
        request = lane_request(fx.GENESIS, fx.ANCHOR, 34)
        ticket = _id(_tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request))).hex()
        assignment = dict(range="34", request_id=request, ticket=ticket,
                          start="150008500000000000000", end="150008750000000000000",
                          target_numerator="55", target_denominator="2")
        work, root = self.cycle.compute_planned(assignment, self.native)
        self.seal = self.cycle._planned_report_path(ticket)
        self.original = self.seal.read_bytes()
        _, body = self.cycle._retained_report(ticket, root)
        self.report, self.path, state = self.cycle._owned_compact_report(
            fx.ANCHOR, work, root, 34, None, body, dict(details_root="ab"*32))
        self.cycle._stage_owned_compact_report(fx.ANCHOR, fx.ANCHOR, self.report, self.path, state, None)
        self.assertEqual(len(self.submissions), 1)
        signature = self.submissions[0]
        self.claim = self.report.claim(signature)
        self.inclusion = dict(range="34", round=34, owner=fx.OWNER, count_root=self.report.count_root,
                              scientific_root=self.report.scientific_root, signature=signature, height=fx.HEIGHT,
                              block=fx.REPORT, parent=fx.ANCHOR, anchor=fx.ANCHOR, position=0, path=[],
                              commitment=self.report.batch_root(), seed=dict(block=fx.SEED, material="ef"*32))
        self.audit = self.handoff._audit(self.report, self.inclusion)
        self.commitment = CountCommitment(fx.GENESIS, request, body["computed"]["counts"], salts=state["salts"])
        self.actors = (fx.AUDITOR, fx.OTHER)
        self.answers = []
        for slot, actor in enumerate(self.actors):
            salts = [self.commitment.salts[i] for i in self.audit.partitions[slot]]
            challenge = self.audit.answer_challenge(slot, actor, tuple("100" for _ in salts), salts)
            self.answers.append(sign(actor, challenge))
        # The first gateway still knows the placement. Save it through the worker's normal scan.
        [(path, _, report, _)] = list(self.handoff._inspect(self.tip, rebind=True))
        self.assertEqual((path, report), (self.path, self.report))
        self.retained = path.with_suffix(".inclusion")
        self.before = self.retained.read_bytes()
        self.tip = self.next_tip
        self.start_worker()

    @staticmethod
    def verify(actor, message, signature):
        return signature == sign(actor, message)

    def start_worker(self):
        client = LightWorkClient("https://offline.invalid", fx.GENESIS, "1"*64)
        client._exchange_at = self.exchange
        client.stage_compact_report = self.stage
        self.cycle = LightTicketCycle(client, state=self.folder, actor="offline", actor_script=fx.OWNER,
                                      sign=lambda msg: sign(fx.OWNER, msg))
        self.handoff = worker.CompactAuditHandoff(self.cycle, self.audits, self.verify, lambda _: None)
        gateway = SimpleNamespace(archive_free_gold=True, genesis=fx.GENESIS, _call=self.rpc,
                                  _ready_head=lambda *args: self.head(), gold_audit_anchor_recovery_at=lambda h: True)
        self.batches = PlannedGoldSettlement(gateway, str(self.folder / "empty-peer.sqlite")).batches

    def head(self):
        return dict(ready=True, genesis=fx.GENESIS, head_hash=self.tip, head_height=fx.HEIGHT + 2)

    def rpc(self, method, params):
        if method == "getpgnworkview":
            self.assertEqual(params, ["audits", 0, 1, self.report.request])
            return dict(state=dict(bestblockhash=self.tip), audits=[])
        self.assertEqual(method, "getpgngoldreportanchor")
        self.calls.append(params)
        self.assertEqual(params, [self.next_tip, fx.HEIGHT, fx.REPORT, self.claim])
        inclusion = self.inclusion if self.recovered else dict(self.inclusion, block="19"*32)
        return dict(self.head(), request_id=self.report.request, inclusion=inclusion)

    def stage(self, anchor, parent, report, signature, **kw):
        self.assertEqual(report, self.report)
        self.assertTrue(self.verify(fx.OWNER, self.report.challenge(parent), signature))
        self.submissions.append(signature)
        return dict(report_staged=True)

    def exchange(self, endpoint, method, route, schema, payload):
        if route == "/v1/status":
            return self.head()
        if route == "/v1/planned-gold-inclusion":
            if self.tip == fx.TIP:
                return dict(self.head(), request_id=self.report.request, inclusion=self.inclusion)
            return self.batches.inclusion(payload)
        if route == "/v1/compact-audit-offer":
            job = payload["job"]
            self.assertEqual((job["request_id"], job["report_block"], job["seed_block"]),
                             (self.report.request, fx.REPORT, fx.SEED))
            slot = job["slot"]
            self.offers.append(slot)
            return dict(self.head(), id=job_id(job), auditor=self.actors[slot], answer=self.answers[slot])
        self.assertEqual(route, "/v1/compact-receipts-stage")
        self.receipts.append(payload["receipt"])
        return dict(self.head(), staged=[self.report.request])

    def test_exact_signed_claim_reuses_two_answers_and_submits_only_once(self):
        prepared = self.handoff.prepare_gold_candidates(lambda: False, expected_head=self.tip)
        self.assertEqual(prepared, (self.tip, {}, []))
        self.assertEqual(self.offers, [0, 1])
        self.assertEqual(len(self.calls), 1)
        expected = self.audit.receipt(self.commitment.open_for(self.audit), self.actors, self.answers,
                                      self.submissions[0], self.verify, self.cycle.sign)
        self.assertEqual(self.receipts, [receipt_batch([expected])])
        self.assertEqual(self.handoff._ready(self.path, self.inclusion, self.report), expected)
        self.assertEqual(self.handoff.prepare_gold_candidates(lambda: False, expected_head=self.tip), prepared)
        self.assertEqual((len(self.submissions), len(self.receipts), len(self.calls)), (1, 1, 1))
        self.assertEqual(worker.read_state(self.retained), dict(head=self.tip, inclusion=self.inclusion))
        self.native.assert_called_once()
        self.audits.assert_not_called()
        self.assertEqual(self.seal.read_bytes(), self.original)

    def test_different_carrier_cannot_replace_the_retained_claim(self):
        self.recovered = False
        with self.assertRaisesRegex(CoreObservationError, "recovered Gold report anchor"):
            self.handoff.prepare_gold_candidates(lambda: False, expected_head=self.tip)
        self.assertEqual((len(self.calls), len(self.submissions), self.receipts, self.offers), (1, 1, [], []))
        self.native.assert_called_once()
        self.audits.assert_not_called()
        self.assertEqual(self.retained.read_bytes(), self.before)
        self.assertEqual(self.seal.read_bytes(), self.original)
