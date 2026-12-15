"""C35 — duplicate and foreign discoveries cannot replace active acceptances."""
import json
from incident_gold_publications import Publications


class GoldIdentity(Publications):
    def test_duplicate_and_wrong_gap_on_retry(self):
        self.ticket(35, 2)
        self.assertEqual(self.publish(), "pending_gold")
        self.records.append(self.records[0])
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            self.publish()
        self.records.pop()
        p = self.folder / "network-acceptance.json"
        original = p.read_bytes()
        p.write_text(json.dumps(dict(json.loads(original), gap=self.records[1]["gap"])))
        self.restart()
        with self.assertRaisesRegex(ValueError, "discovery"):
            self.publish()
        self.assertEqual(len(self.blocks), 1)
        p.write_bytes(original)
        self.assertEqual(self.publish(), "accepted")
        self.assertEqual(self.publish(), "accepted")
        self.assertEqual(len(self.blocks), 2)
        self.verify_catalogue()
