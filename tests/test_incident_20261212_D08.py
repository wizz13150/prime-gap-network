"""D08 — a busy builder and a failed read must leave a third catalogue reachable."""
import unittest
import test_gold_before_stage as f


class D08(unittest.TestCase):
    setUp = f.GoldBeforeStage.setUp

    def test_two_failed_catalogues_do_not_discard_or_block_third(self):
        order = ["11" * 32, "22" * 32, "33" * 32]
        for request in reversed(order):
            work = dict(self.work, request_id=request)
            sealed = f.seal_report(self.computed, work, nonce="11" * 32)
            self.miner._retain_gold_followups(work, sealed, dict(numerator="26", denominator="1"),
                                              "33" * 32, "33" * 32, None, None)
        self.builder.side_effect = [RuntimeError("busy"), OSError("read interrupted"), self.evidence]
        self.client.settled_compact_report = f.Mock(return_value=dict(details_root="33" * 32))
        result = self.miner.publish_audited_gold_followup("native")
        self.assertTrue(result["accepted"])
        self.client.submit_planned_gold.assert_called_once()
        self.assertEqual(self.client.submit_planned_gold.call_args.args[1], order[-1])
        for request in order[:2]:
            self.assertTrue((self.root / "gold-followups" / (request + ".json")).is_file())
