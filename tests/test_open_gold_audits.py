"""Plan 81, step 3, phase 5: issuer-free Gold audits opened on the beacon (open_gold_audits.py).

1. The miner opens with another key of its own; the samples come from the beacon, not from the challenger.
2. Any node checks the opening: both signatures bind this miner and this challenger to this report.
3. A drawn auditor recomputes its counts and signs one answer per slot; the miner never answers.
4. The receipt needs two distinct auditors and Core's verdict; Core's refusal stops it.
5. Verified receipts are carried by the next Gold block, alone or as a batch in Core's order.
6. Issuer chains never reach this module.
"""
from base64 import b64encode
from contextlib import ExitStack
from hashlib import sha256
from pathlib import Path
import json
import sys
import unittest
from unittest import mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
import gold_audit_proof  # noqa: E402
import open_gold_audits  # noqa: E402
from gold_audit_proof import GoldReport  # noqa: E402
from gold_chain_rules import SELF_RESERVATION_RULES, open_audit_seed, rules_for  # noqa: E402
from open_gold_audits import (BATCH_TAG, OpenGoldAuditError, OpenGoldAuditOpening, OpenReceipts, answer,  # noqa: E402
                              choose_answers, open_audit, qualify)
from ticket_intent import _id  # noqa: E402

CHAIN = "a1" * 32
OLD = "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"
BEACON = "be" * 32
REQUEST = "b2" * 32
OWNER = "0014" + "11" * 20
CHALLENGER = "0014" + "12" * 20
AUDITOR = "0014" + "22" * 20
OTHER = "0014" + "33" * 20
LEASE = "599d136b00000000160014" + "11" * 20 + "01" * 16 + "47" + "30" * 71 + "e1" * 32 + "07" + "00" * 7
COUNTS = tuple(range(100, 200))


def self_rules(genesis):
    return SELF_RESERVATION_RULES if genesis == CHAIN else rules_for(genesis)


def sign(script, message):
    return b64encode(sha256(f"{script}|{message}".encode()).digest()).decode()


def verify(script, signature, message):
    return signature == sign(script, message)


class FakeCountProof:
    count_root = "c0" * 32

    def __init__(self):
        self.opened = None

    def open(self, indices):
        self.opened = tuple(indices)
        return bytes([0x4B]) + b"\x01" * 96 + b"".join(COUNTS[i].to_bytes(8, "little") for i in indices)


def report(chain=CHAIN):
    return GoldReport(chain, REQUEST, 7, 0, OWNER, FakeCountProof.count_root, "5c" * 32, LEASE)


class OpenGoldAuditsTest(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        for module in (open_gold_audits, gold_audit_proof):
            stack.enter_context(mock.patch.object(module, "rules_for", self_rules))
        self.proof = FakeCountProof()
        self.opening = open_audit(report(), BEACON, CHALLENGER, sign, self.proof, nonce="9a" * 32)

    def test_miner_opens_with_another_key_and_beacon_samples(self):
        o = self.opening
        self.assertEqual(o.seed, open_audit_seed(CHAIN, BEACON, REQUEST, report().identity[::-1].hex()))
        self.assertEqual(self.proof.opened, tuple(i for slot in o.partitions for i in slot))
        self.assertEqual(o.sampled_counts(), tuple(COUNTS[i] for i in self.proof.opened))
        other = open_audit(report(), BEACON, OTHER, sign, FakeCountProof(), nonce="9b" * 32)
        self.assertEqual(other.partitions, o.partitions, "the challenger chooses nothing")
        moved = open_audit(report(), "bf" * 32, CHALLENGER, sign, FakeCountProof(), nonce="9a" * 32)
        self.assertNotEqual(moved.seed, o.seed, "another beacon, other samples")
        with self.assertRaisesRegex(OpenGoldAuditError, "cannot open its own"):
            open_audit(report(), BEACON, OWNER, sign, FakeCountProof())

    def test_any_node_checks_the_opening(self):
        self.assertTrue(self.opening.verify(verify))
        wire = json.loads(json.dumps(self.opening.to_wire()))
        self.assertEqual(OpenGoldAuditOpening.from_wire(wire), self.opening)
        forged = OpenGoldAuditOpening.from_wire({**wire, "acknowledgement": sign(OTHER, "x")})
        self.assertFalse(forged.verify(verify))
        moved = OpenGoldAuditOpening.from_wire({**wire, "beacon": "bf" * 32})
        self.assertFalse(moved.verify(verify), "the signatures bind the beacon")
        with self.assertRaises(OpenGoldAuditError):
            OpenGoldAuditOpening.from_wire({**wire, "ticket": None})

    def test_auditor_recomputes_and_signs_both_slots(self):
        asked = []
        answers = answer(self.opening, AUDITOR, lambda i: asked.append(i) or COUNTS[i], sign)
        self.assertEqual(tuple(asked), self.proof.opened)
        self.assertEqual([a["slot"] for a in answers], [0, 1])
        for a in answers:
            challenge = self.opening.audit.answer_challenge(a["slot"], AUDITOR, tuple(map(str, a["counts"])))
            self.assertTrue(verify(AUDITOR, a["signature"], challenge))
        with self.assertRaisesRegex(OpenGoldAuditError, "never audits"):
            answer(self.opening, OWNER, lambda i: COUNTS[i], sign)

    def test_receipt_needs_two_auditors_and_core(self):
        one = answer(self.opening, AUDITOR, lambda i: COUNTS[i], sign)
        self.assertIsNone(choose_answers(self.opening, one))
        both = one + answer(self.opening, OTHER, lambda i: COUNTS[i], sign)
        chosen = choose_answers(self.opening, both)
        self.assertEqual({a["actor"] for a in chosen}, {AUDITOR, OTHER})
        calls = []

        def core(verdict):
            def call(method, params):
                calls.append((method, params))
                return verdict
            return call

        good = dict(answers_verified=True, compact_counts_opening_verified=True, challenge_anchor=BEACON,
                    audit_seed=self.opening.seed, report_id=self.opening.report_id, receipt_hex="ab" * 200)
        self.assertEqual(qualify(core(good), self.opening, both), "ab" * 200)
        method, params = calls[-1]
        self.assertEqual(method, "pgnpreviewearlyaudit")
        self.assertEqual(params[:6], [BEACON, self.opening.claim, CHALLENGER, "9a" * 32, self.opening.pledge,
                                      self.opening.opening])
        for verdict in ({**good, "answers_verified": False}, {**good, "audit_seed": "00" * 32},
                        {**good, "receipt_hex": "zz"}):
            with self.assertRaises(OpenGoldAuditError):
                qualify(core(verdict), self.opening, both)
        with self.assertRaisesRegex(OpenGoldAuditError, "Two distinct"):
            qualify(core(good), self.opening, one)

    def test_solo_bootstrap_lets_a_miner_alone_be_audited(self):
        # Core's draw says solo: the miner answers both slots of its own Gold and that is a receipt.
        own = answer(self.opening, OWNER, lambda i: COUNTS[i], sign, solo=True)
        self.assertEqual([a["actor"] for a in own], [OWNER, OWNER])
        self.assertIsNone(choose_answers(self.opening, own))
        chosen = choose_answers(self.opening, own, solo=True)
        self.assertEqual([a["actor"] for a in chosen], [OWNER, OWNER])
        two = own + answer(self.opening, AUDITOR, lambda i: COUNTS[i], sign)
        self.assertEqual({a["actor"] for a in choose_answers(self.opening, two, solo=True)}, {AUDITOR})  # a third party first (audit 9 Dec)
        self.assertEqual({a["actor"] for a in choose_answers(self.opening, two)} if choose_answers(self.opening, two)
                         else set(), set())  # strict: the miner's answers do not count, one auditor is not enough

    def test_next_gold_carries_receipts(self):
        store = OpenReceipts()
        self.assertIsNone(store.collect())
        store.add("02" + "00" * 31, "aa" * 100)
        self.assertEqual(store.collect(), "aa" * 100)
        self.assertIsNone(store.collect(winner="02" + "00" * 31), "a Gold never carries its own receipt")
        store.add("01" + "00" * 31, "bb" * 100)
        batch = bytes.fromhex(store.collect())
        self.assertTrue(batch.startswith(BATCH_TAG + b"\x02"))
        first = sorted(["02" + "00" * 31, "01" + "00" * 31], key=_id)[0]
        self.assertEqual(batch[len(BATCH_TAG) + 2:len(BATCH_TAG) + 102], bytes.fromhex("aa" * 100 if first.startswith("02") else "bb" * 100))
        store.settled("01" + "00" * 31)
        self.assertEqual(store.collect(), "aa" * 100)

    def test_issuer_chains_never_open(self):
        with self.assertRaisesRegex(OpenGoldAuditError, "enrolls"):
            open_audit(report(OLD), BEACON, CHALLENGER, sign, FakeCountProof())


if __name__ == "__main__":
    unittest.main()
