"""D06 — synthetic evidence for 164 and 195. The historical refusal is unknown."""
import json
import unittest
import test_gold_before_stage as f
from report_commitment import digest


class D06(unittest.TestCase):
    def test_proof_failure_diagnostic_and_retry_inputs_survive(self):
        for ticket in (164, 195):
            with self.subTest(ticket=ticket):
                t = f.GoldBeforeStage()
                t.setUp()
                try:
                    # Synthetic gap on the exact ticket interval. No historical proof was retained.
                    span = 250_000_000_000_000
                    start = 150_000_000_000_000_000_000 + (ticket - 1) * span
                    t.work.update(range=ticket - 1, start=str(start), length=str(span))
                    t.best = dict(lower_prime=str(start + 1), upper_prime=str(start + 1601), gap=1600)
                    t.computed["body"].update(start=str(start), end=str(start + span),
                                              positions=str(span), best=[t.best])
                    t.computed["sha256"] = digest(t.computed["body"])
                    t.sealed = f.seal_report(t.computed, t.work, nonce="11" * 32)
                    t.source.write_bytes(f.canonical_bytes(t.sealed))
                    t.builder.side_effect = OSError(f"ticket {ticket}\nproof unavailable")
                    t.miner._hour_ends.value = f.cycle.monotonic() + 0.1
                    t.miner._hour_ends.next_wait = 1.0
                    result = t.publish()
                    self.assertTrue(result["report_staged"])
                    self.assertEqual(result["gold_proof_error"], f"ticket {ticket} proof unavailable")
                    t.client.submit_planned_gold.assert_not_called()
                    retained = json.loads(t.journal.read_bytes())
                    self.assertEqual(retained["sealed"], t.sealed)
                    self.assertEqual(retained["sealed"]["body"]["computed"]["best"][0], t.best)
                    self.assertEqual(retained["target"], dict(numerator="26", denominator="1"))
                    # Restart after audit settlement, preserving only the persisted intent.
                    t.client.settled_compact_report = f.Mock(return_value=dict(details_root="33" * 32))
                    block = f"{ticket:064x}"
                    t.client.submit_planned_gold.return_value.update(block=block, height=ticket)
                    t.builder.side_effect = None
                    t.builder.return_value = dict(t.evidence, lower_prime=t.best["lower_prime"])
                    miner = f.cycle.LightTicketCycle(t.client, actor="miner", actor_script=t.work["miner_script"],
                                                     sign=lambda _: "AQ==", state=t.root)
                    self.assertTrue(miner.publish_audited_gold_followup("native")["accepted"])
                    path = t.folder / "gold-confirmations" / f"{start + 1}-1600.json"
                    self.assertEqual(json.loads(path.read_bytes())["block"], block)
                    t.client.submit_planned_gold.assert_called_once()
                finally:
                    t.doCleanups()
