"""Pillar (11 Dec 2026): a Gold is never lost to what only rides along in its block (open audit witness,
rosette claims). gold_template_attempts gives the fallbacks; the Gold, claim, batch and receipts stay."""
from pathlib import Path
import sys, unittest
P = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(P / "src/engine/gold"), str(P / "src/protocol"), str(P / "src/engine/runtime_host")]
from planned_gold_settlement import gold_template_attempts


class GoldTemplateAttempts(unittest.TestCase):
    def test_witness_then_rosettes_are_left_out(self):
        built = ["proof", None, None, None, "claim", "root", "audits", "s1", "s2", "rosettes", "witness", None, 7]
        attempts = gold_template_attempts(built)
        self.assertEqual([label for label, _ in attempts], [None, "the open audit witness", "the rosette claims"])
        self.assertEqual(attempts[0][1], built)
        self.assertEqual(attempts[1][1], built[:10] + [None, None, 7])
        self.assertEqual(attempts[2][1], built[:9] + [None, None, None, 7])
        for _, attempt in attempts:
            self.assertEqual(attempt[:9], built[:9])
            self.assertEqual(attempt[12], 7)

    def test_nothing_to_leave_out_is_one_attempt(self):
        self.assertEqual(gold_template_attempts(["proof"]), [(None, ["proof"])])
        plain = ["proof", None, None, None, "claim", "root", None]
        self.assertEqual(len(gold_template_attempts(plain)), 1)

    def test_witness_alone(self):
        built = ["proof", None, None, None, "claim", "root", None, None, None, None, "witness"]
        attempts = gold_template_attempts(built)
        self.assertEqual([label for label, _ in attempts], [None, "the open audit witness"])
        self.assertEqual(attempts[1][1][10], None)


if __name__ == "__main__":
    unittest.main()
