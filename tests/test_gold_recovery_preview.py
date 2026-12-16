"""GP (12 décembre) — Échec local, règlement simulé et refus Core -25 avant reprise."""
import json
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

import test_gold_before_stage as fx
import test_audit_offer_refused as wire
import light_gateway
import loopback_http
from planned_gold_settlement import PlannedGoldSettlement


class FollowupAfterCoreRefusal(unittest.TestCase):
    def test_persistent_core_refusal_keeps_exact_intent_until_explicit_claim(self):
        gold = fx.GoldBeforeStage()
        self.addCleanup(gold.doCleanups)
        gold.setUp()
        gold.builder.side_effect = OSError("proof temporarily unavailable")
        gold.miner._hour_ends.value = fx.cycle.monotonic() + 0.1
        gold.miner._hour_ends.next_wait = 1.0
        self.assertTrue(gold.publish()["gold_proof_needs_attention"])
        self.assertTrue(gold.journal.exists(), "staging near the deadline lost the follow-up")
        original = gold.journal.read_bytes()
        intent = json.loads(original)
        self.assertEqual(intent["sealed"], gold.sealed)
        gold.client.submit_planned_gold.assert_not_called()
        gold.builder.side_effect = None
        gold.builder.return_value = gold.evidence
        gold.client.settled_compact_report = Mock(return_value=dict(details_root=intent["commitment"]))
        chain = gold.client.genesis
        head = dict(head_hash=gold.parent, genesis=chain, ready=True, head_height=42)
        calls, outcomes = [], []
        allowed = False

        def core(method, args):
            self.assertEqual(method, "getpgnscientificwork")
            request, root, _, claim, commitment, candidate = args
            self.assertEqual((request, root), (intent["request"], intent["commitment"]))
            self.assertIsNone(claim)
            self.assertIsNone(commitment)
            calls.append(candidate)
            if not allowed:
                raise light_gateway.CoreRpcError(-25, "synthetic refusal of an audited follow-up")
            return dict(schema="PGN_NATIVE_SCIENTIFIC_WORK1", genesis=chain, parent=head["head_hash"],
                        report_root=root, gold_candidate=candidate, height=head["head_height"] + 1,
                        request_id=request, accepted=False, target_numerator="26", target_denominator="1")

        gateway = light_gateway.LightGateway(SimpleNamespace(call=core), chain)
        gateway.archive_free_gold = True
        gateway._ready_head = lambda parent, purpose: head
        settlement = PlannedGoldSettlement(gateway, str(gold.root / "settlement.sqlite"))
        work = wire.client.LightWorkClient("https://offline.invalid", chain, "1" * 64)
        endpoint = work.preferred_gateway
        work._gold_followup_heads[endpoint] = gold.parent

        def exchange(actual, method, route, schema, payload):
            self.assertEqual((actual, method, route), (endpoint, "POST", "/v1/planned-gold-work"))
            code, body = loopback_http.work_operation_result(settlement.prepare, payload)
            outcomes.append(int(code))
            with patch.object(wire.client, "HTTPSConnection", wire.connection_answering(wire.Reply(int(code), body))), \
                    patch.object(wire.client, "certificate_key_pin", lambda ignored: endpoint[2]):
                return wire.client.LightWorkClient._exchange_at(work, endpoint, method, route, schema, payload)

        work._exchange_at = exchange
        gold.client.planned_gold_work = work.planned_gold_work
        gold.client.submit_planned_gold.return_value.update(height=43, block="55" * 32)

        def restart():
            return fx.cycle.LightTicketCycle(gold.client, actor="miner", actor_script=gold.work["miner_script"],
                                             sign=lambda _: "AQ==", state=gold.root)

        for _ in range(2):
            with self.assertRaises(wire.client.WorkServiceUnavailable):
                restart().publish_audited_gold_followup("native")
            self.assertEqual(gold.journal.read_bytes(), original)
            gold.client.submit_planned_gold.assert_not_called()
        self.assertEqual(outcomes, [503, 503])
        allowed = True
        self.assertTrue(restart().publish_audited_gold_followup("native")["accepted"])
        self.assertEqual(outcomes, [503, 503, 200])
        self.assertEqual(calls, [dict(lower_prime=gold.best["lower_prime"], gap=str(gold.best["gap"]))] * 3)
        gold.client.submit_planned_gold.assert_called_once()
        [confirmation] = (gold.folder / "gold-confirmations").glob("*.json")
        self.assertEqual(json.loads(confirmation.read_bytes())["block"], "55" * 32)
