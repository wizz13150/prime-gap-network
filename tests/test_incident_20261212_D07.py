"""D07 — two successive proof failures must not downgrade the third attempt."""
import json
import unittest
import test_gold_before_stage as f


class D07(unittest.TestCase):
    setUp = f.GoldBeforeStage.setUp
    publish = f.GoldBeforeStage.publish
    catalogue = f.GoldBeforeStage.catalogue

    def test_retry_native_and_replacement_before_staging(self):
        self.catalogue()
        self.builder.side_effect = [OSError("native busy"), RuntimeError("replacement busy"), self.evidence]
        for _ in range(2):
            with self.assertRaises(f.WorkServiceUnavailable):
                self.publish()
            self.client.stage_compact_report.assert_not_called()
            self.client.submit_planned_gold.assert_not_called()
            self.assertEqual(json.loads(self.source.read_bytes()), self.sealed)
        self.assertTrue(self.publish()["accepted"])
        self.assertEqual(self.builder.call_args_list, [self.builder.call_args] * 3)
        self.assertEqual(self.sign.call_args.kwargs["gold_candidate"], self.candidate)
        self.client.stage_compact_report.assert_called_once()
        self.client.submit_planned_gold.assert_called_once()
