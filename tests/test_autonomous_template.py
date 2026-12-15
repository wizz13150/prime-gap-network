"""Offline parameter transport. The batch provider validates the report bodies."""
from dataclasses import replace
from pathlib import Path
import sys
import unittest

P = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(P / "src/engine/gold"), str(P / "src/protocol"), str(P / "src/engine/runtime_host")]
from autonomous_deposit import DEPOSIT_TAG
from gold_audit_proof import GOLD_MAX_BASE_BYTES
from gold_chain_rules import WEEKLY_AUDIT_RULES
from horizon_gold_proof import push
from planned_gold_settlement import gold_template_attempts, with_autonomous_deposits


RULES = replace(WEEKLY_AUDIT_RULES, autonomous_audits_from=2)
CLAIM = ["proof", None, None, None, "claim", "root", "audits"]
# Distinct opaque bodies in deliberate nonlexical order to catch reordering.
SCRIPTS = tuple(b"\x6a" + push(DEPOSIT_TAG) + push(body) for body in (b"second", b"first"))


class AutonomousTemplate(unittest.TestCase):
    def test_only_new_claims_at_activation_need_deposits(self):
        for parameters, rules, height in ((CLAIM, WEEKLY_AUDIT_RULES, 2), (CLAIM, RULES, 1),
                                          (["proof"], RULES, 2), (["proof"] + [None] * 12, RULES, 3)):
            with self.subTest(parameters=parameters, height=height):
                self.assertEqual(with_autonomous_deposits(parameters, rules, height, ()), parameters)
                with self.assertRaises(ValueError):
                    with_autonomous_deposits(parameters, rules, height, SCRIPTS)
        with self.assertRaises(ValueError):
            with_autonomous_deposits(CLAIM, RULES, 2, ())

    def test_padding_and_existing_fields(self):
        built = with_autonomous_deposits(CLAIM, RULES, 2, SCRIPTS)
        self.assertEqual(built, CLAIM + [None] * 7 + [[script.hex() for script in SCRIPTS]])
        self.assertEqual(len(CLAIM), 7)
        with self.assertRaises(ValueError):
            with_autonomous_deposits(built, RULES, 2, SCRIPTS[::-1])
        with self.assertRaises(ValueError):
            with_autonomous_deposits(built, RULES, 1, ())

    def test_every_retry_preserves_deposits_and_handover(self):
        original = CLAIM + [None, None, "rosettes", "witness", "payment", 7, "handover"]
        built = with_autonomous_deposits(original, RULES, 3, SCRIPTS)
        attempts = gold_template_attempts(built)
        self.assertEqual(len(attempts), 3)
        for (_, attempt), removed in zip(attempts, ((), (10,), (10, 9)), strict=True):
            expected = original.copy()
            for index in removed:
                expected[index] = None
            self.assertEqual(attempt, expected + [[script.hex() for script in SCRIPTS]])
        self.assertEqual(len(original), 14)

    def test_rejects_bad_envelopes_and_total_overflow(self):
        large = b"\x6a" + push(DEPOSIT_TAG) + push(bytes(GOLD_MAX_BASE_BYTES // 2))
        for scripts in (list(SCRIPTS), (SCRIPTS[0].hex(),), (b"",), (b"\x6a" + push(b"other") + push(b"x"),),
                        (SCRIPTS[0] + b"\x00",), (large, large)):
            with self.assertRaises(ValueError):
                with_autonomous_deposits(CLAIM, RULES, 2, scripts)


if __name__ == "__main__":
    unittest.main()
