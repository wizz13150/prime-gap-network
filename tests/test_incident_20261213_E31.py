"""E31. Ticket 639 and 643 were settled in the same H162 receipt block.

Projected from ancres-h487.json and the direct request rows of plages.json.
The header hashes below H487, actor and details root are stand-ins. This
tests the engine's exact match, not a reconstruction of the raw witnesses,
a payout or attribution of the delay to a particular engine version.
"""
from types import SimpleNamespace
import unittest

from test_opening_place import CHAIN, OWNER, CompactGoldBatches, CoreObservationError
from light_work_client import LightWorkClient, WorkConfirmedReportMismatch
from self_reservations import lane_request


HEAD = "ce7fe07eb074212a8a819e205386e29f6216c24a4216d970ba2488e0cf53b7a2"
REQUEST = "c78dc818daa675b8c912de50aead1f457b6e89142d572beaf9dbdddcef435933"
ROOT = "75a400e5f1711b265a2a3f8b5cfab6580e462a25e24201dc0f71b518af973008"
ROOT_643 = "05ddd1b030b2c799c998ac34d144c5d5fb97c60e1d7c35d85353cf3815aeb4fd"
COMMIT, BLOCK = "a1" * 32, "a3" * 32


class SameReceiptBlock(unittest.TestCase):
    def setUp(self):
        self.head = dict(head_hash=HEAD, head_height=487)
        self.report = SimpleNamespace(chain=CHAIN, request=lane_request(CHAIN, CHAIN, 638), owner=OWNER,
                                      identity=bytes.fromhex(ROOT)[::-1], scientific_root="77" * 32)
        self.assertEqual(self.report.request, REQUEST)
        self.audit = dict(request_id=REQUEST, audited=True, details_root=self.report.scientific_root,
                          report_kind="gold", jobs=[dict(slot=i, state="passed", attempt=0, issued=159,
                                                        passed_height=162) for i in (0, 1)])
        # Core only projects challenge_anchor when commitment_height equals height.
        self.row = dict(request_id=REQUEST, miner_script=OWNER, report_root=ROOT, height=162, block=BLOCK,
                        commitment_block=COMMIT, commitment_height=157, gold=True)
        self.batches = CompactGoldBatches.__new__(CompactGoldBatches)
        self.batches.gateway = SimpleNamespace(genesis=CHAIN, _call=self.rpc)
        self.client = LightWorkClient.__new__(LightWorkClient)
        self.client.genesis = CHAIN
        self.client._exchange = self.exchange

    def exchange(self, verb, route, schema, payload):
        self.assertEqual((verb, route, schema), ("POST", "/v1/planned-gold-inclusion",
                                                "PGN_LIGHT_COMPACT_INCLUSION_V1"))
        self.assertEqual(payload, dict(head_hash=HEAD, request_id=REQUEST))
        return dict(self.head, ready=True, request_id=REQUEST,
                    confirmed_report=self.batches._confirmed_report(HEAD, REQUEST))

    def rpc(self, method, params):
        if method == "getpgnauditstate":
            self.assertEqual(params, [0, 1, REQUEST, None, HEAD])
            return [self.audit]
        if method == "getblockhash":
            self.assertEqual(params, [162])
            return BLOCK
        self.assertEqual((method, params), ("getpgnworkview", ["audits", 0, 1, REQUEST]))
        return dict(state=dict(bestblockhash=HEAD), reports=[self.row], audits=[self.audit])

    def test_commitment_and_two_passed_slots_have_distinct_heights(self):
        recorded = self.client.observe_compact_report(HEAD, self.report)["confirmed_report"]
        self.assertEqual(self.client.settled_compact_report(HEAD, REQUEST, OWNER), recorded)
        self.assertEqual((recorded["commitment_height"], recorded["commitment_block"],
                          recorded["height"], recorded["report_root"]), (157, COMMIT, 162, ROOT))
        self.assertEqual(self.batches._settlement(self.report, self.head), dict(height=162, block=BLOCK))

    def test_miner_refuses_the_other_gold_root_at_same_height(self):
        self.row.update(report_root=ROOT_643)
        with self.assertRaises(WorkConfirmedReportMismatch):
            self.client.observe_compact_report(HEAD, self.report)

    def test_same_height_does_not_identify_a_report_or_branch(self):
        for changed in (dict(request_id=lane_request(CHAIN, CHAIN, 642)), dict(report_root=ROOT_643),
                        dict(block="ba" * 32)):
            with self.subTest(field=next(iter(changed))), self.assertRaises(CoreObservationError):
                self.row = dict(self.row, request_id=REQUEST, report_root=ROOT, block=BLOCK)
                self.row.update(changed)
                self.batches._settlement(self.report, self.head)

    def test_two_distinct_slots_have_to_agree(self):
        for changed in (dict(slot=0), dict(passed_height=161), dict(state="pending")):
            with self.subTest(field=next(iter(changed))), self.assertRaises(CoreObservationError):
                self.audit["jobs"][1] = dict(self.audit["jobs"][0], slot=1)
                self.audit["jobs"][1].update(changed)
                self.batches._settlement(self.report, self.head)
