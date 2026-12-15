"""M8. Compare the actual Python answer path and A2 without any node or miner.

The fixture supplies the role of the authenticated block/eligibility snapshot.
As in test_relay_open_audits, KZG bytes stand in for the native helper. No
successful Core preview is stubbed or inferred. Signatures use the project's
pure Python test framework. No real identities are loaded.
"""
from base64 import b64decode, b64encode
from dataclasses import replace
from hashlib import sha256
from pathlib import Path
from statistics import median
import sys
from time import perf_counter_ns
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_autonomous_opening_proto as baseline  # noqa: E402
from test_framework import key  # noqa: E402
import autonomous_opening_proto as m7  # noqa: E402
import autonomous_witness_proto as m8  # noqa: E402
from compact_audit_worker import answer_open_audit  # noqa: E402
from gold_audit_proof import GoldReport  # noqa: E402
from gold_chain_rules import RULE_TABLE, WEEKLY_AUDIT_RULES  # noqa: E402
from open_gold_audits import OpenGoldAuditOpening, choose_answers, open_audit  # noqa: E402
from relay_open_audits import AnswerKind, OpeningKind  # noqa: E402
from report_commitment import digest  # noqa: E402

CHAIN = next(g for g, rule in RULE_TABLE if rule == WEEKLY_AUDIT_RULES)
START, END, WIDTH, REQUEST = baseline.START, baseline.END, baseline.WIDTH, baseline.REQUEST
A, B, C = baseline.A, baseline.B, baseline.C
OWNER, CHALLENGER = baseline.signer(b"owner"), baseline.signer(b"challenger")
RANKED = (A, B, C) + tuple(baseline.signer(bytes([n])) for n in range(5))
SCRIPTS = tuple(actor for actor, _ in RANKED)
SIGNERS = dict((*RANKED, OWNER, CHALLENGER))


def beacon(n):
    return n.to_bytes(32, "big").hex()


def report(root):
    # Synthetic reservation, not submitted to Core.
    return GoldReport(CHAIN, REQUEST, 1, 1, OWNER[0], root, "12"*32, "01")


def sign_text(actor, message):
    return b64encode(SIGNERS[actor](sha256(message.encode()).digest())).decode()


def verify_text(actor, signature, message):
    return baseline.verify(actor, b64decode(signature, validate=True), sha256(message.encode()).digest())


class CountFixture:
    """Only replaces native proof generation, never the answer comparison."""
    commitment = bytes([1])*48
    count_root = sha256(commitment).hexdigest()

    def __init__(self, values):
        self.values = values

    def open(self, indices):
        return b"\x4b" + self.commitment + bytes([2])*48 + b"".join(
            self.values[i][0].to_bytes(8, "little") for i in indices)


def current_opening(values, number):
    fixture = CountFixture(values)
    opening = open_audit(report(fixture.count_root), beacon(number), CHALLENGER[0], sign_text, fixture)
    wire = OpeningKind.encode(CHAIN, opening)
    parsed = OpeningKind(SimpleNamespace(genesis=CHAIN))._opening(wire)
    if not isinstance(parsed, OpenGoldAuditOpening) or not parsed.verify(verify_text):
        raise AssertionError("Invalid owner or challenger signature")
    return parsed


def public_counts(opening):
    return dict(zip(sum(opening.partitions, ()), opening.sampled_counts(), strict=True))


def current_answers(opening, actor, count_for):
    """Call the unchanged worker. Only the native compute callback is replaced."""
    def run_jobs(jobs):
        reports = []
        for job in jobs:
            lo, hi = int(job["start"]), int(job["end"])
            index = (lo - START) // WIDTH
            if (lo, hi) != (START + WIDTH*index, START + WIDTH*(index + 1)):
                raise AssertionError("Unexpected job boundary")
            body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", start=str(lo), end=str(hi),
                        positions=str(hi - lo), ticket_id=job["ticket_id"],
                        policy_sha256=job["threshold_policy"]["sha256"],
                        counts=[str(count_for(index))] + ["0"]*99, best=[])
            reports.append(dict(body=body, sha256=digest(body), network_accepted=False))
        return reports

    work = dict(ticket=REQUEST, start=str(START), end=str(END), target_numerator="55", target_denominator="2")
    return answer_open_audit(opening.audit, work, actor, run_jobs, lambda msg: sign_text(actor, msg))


def current_check(opening, actor, answers):
    # A and B have drawn ranks in this fixture. Do not stub AnswerKind.verify.
    service = SimpleNamespace(genesis=CHAIN, settled=set(), openings={opening.subject: (opening, None)},
                              answers={}, _verify=verify_text,
                              draw_of=lambda o, a: dict(drawn=a in SCRIPTS[:2], audited=False,
                                                        bootstrap=False, ranked=list(SCRIPTS)))
    return AnswerKind(service).verify(AnswerKind.encode(CHAIN, opening, actor, answers))


def make_round(root, number):
    return m8.Round(report(root), beacon(number), CHALLENGER[0], SCRIPTS)


def prove(draw, actor, slot, source):
    return m8.answer(key, draw, actor[0], slot, (source(i) for i in draw.partitions[slot]), actor[1])


def fresh(i):
    return m7.compute_centile(START, END, i)


def prove_pair(draw, source=fresh):
    return (prove(draw, A, 0, source), prove(draw, B, 1, source))


def assemble(draw, data, answers):
    return m8.assemble(key, draw, data, answers, baseline.verify)


def accepted(draw, receipt):
    return m8.verify_receipt(key, draw, receipt, baseline.verify)


class ComparisonTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.values = baseline.compute_report()
        # Fixed fixtures chosen to exercise two overlapping indices, including
        # a non-zero count. They are not estimates of overlap probability.
        cls.current, cls.changed = (current_opening(cls.values, n) for n in (4, 50))
        root, cls.data = m8.deposit(key, CHAIN, REQUEST, cls.values)
        cls.first, cls.second = (make_round(root, n) for n in (8, 214))
        cls.original = assemble(cls.first, cls.data, prove_pair(cls.first))
        cls.renewed = assemble(cls.second, cls.data, prove_pair(cls.second))

    def test_current_prior_transfer_and_public_opening_alone(self):
        for known in (dict(enumerate(n for n, _ in self.values)), public_counts(self.current)):
            signed = []
            with patch.object(m7, "compute_centile", side_effect=AssertionError):
                for actor in SCRIPTS[:2]:
                    replies = current_answers(self.current, actor, known.__getitem__)
                    self.assertIs(current_check(self.current, actor, replies), True)
                    signed.extend(replies)
            chosen = choose_answers(self.current, signed)
            self.assertEqual([x["actor"] for x in chosen], list(SCRIPTS[:2]))

    def test_current_new_beacon_resigned_old_counts(self):
        old = public_counts(self.current)
        self.assertEqual(set(old).intersection(public_counts(self.changed)), {0, 37})
        self.assertEqual(old[0], 1)
        signed = []
        for actor in SCRIPTS[:2]:
            with patch.object(m7, "compute_centile", wraps=m7.compute_centile) as calculate:
                replies = current_answers(self.changed, actor, lambda i: old[i] if i in old else fresh(i)[0])
                self.assertEqual(calculate.call_count, 6)  # worker signs both slots
            self.assertIs(current_check(self.changed, actor, replies), True)
            signed.extend(replies)
        self.assertIsNotNone(choose_answers(self.changed, signed))

    def test_current_wrong_signer_old_signature_and_undrawn_are_rejected(self):
        first = current_answers(self.current, A[0], public_counts(self.current).__getitem__)
        self.assertIs(current_check(self.current, B[0], first), False)
        self.assertIs(current_check(self.changed, A[0], first), False)
        outsider = OWNER[0]  # owner outside solo is rejected by the worker itself
        with self.assertRaises(ValueError):
            current_answers(self.current, outsider, lambda i: 0)
        other = current_answers(self.current, C[0], public_counts(self.current).__getitem__)
        self.assertIsNot(current_check(self.current, C[0], other), True)
        self.assertIsNone(choose_answers(self.current, first))
        self.assertIsNotNone(choose_answers(self.current, first, solo=True))

    def test_m8_fresh_peer_checks_both_branches_independently(self):
        with patch.object(m7, "compute_centile", side_effect=AssertionError):
            self.assertTrue(accepted(self.second, self.renewed))
            self.assertTrue(accepted(self.first, self.original))
            self.assertEqual(assemble(self.second, self.data, self.renewed.answers), self.renewed)
        for draw, receipt in ((self.first, self.renewed), (self.second, self.original)):
            with self.assertRaisesRegex(ValueError, "signature|opening"):
                accepted(draw, receipt)

    def test_m8_rewrap_old_centile_proofs_with_fresh_actor_signatures(self):
        # Give the new actors all public material from the former receipt,
        # plus genuine proofs for the six new indices. Only two must fail.
        public = {i: item.proofs[p*64:(p+1)*64]
                  for item, indices in zip(self.original.answers, self.first.partitions, strict=True)
                  for p, i in enumerate(indices)}
        self.assertEqual(set(public).intersection(sum(self.second.partitions, ())), {0, 30})
        with patch.object(m7, "compute_centile", wraps=m7.compute_centile) as calculate:
            for slot, actor in enumerate((A, B)):
                indices = self.second.partitions[slot]
                proofs = []
                for i in indices:
                    if i in public:
                        proofs.append(public[i])
                    else:
                        scalar = m8._scalar(key, CHAIN, REQUEST, i, fresh(i))
                        proofs.append(key.sign_schnorr(scalar, m8._challenge(self.second.scope(actor[0], slot), i)))
                forged = m8.sign_answer(self.second, actor[0], slot, b"".join(proofs), actor[1])
                pair = list(self.renewed.answers)
                pair[slot] = forged
                with self.assertRaisesRegex(ValueError, "centile proof"):
                    accepted(self.second, replace(self.renewed, answers=tuple(pair)))
                with self.assertRaisesRegex(ValueError, "eligible pair"):
                    assemble(self.second, self.data, pair)
            self.assertEqual(calculate.call_count, 6)

    def test_m8_copied_points_even_with_exact_counts_and_wrong_actor(self):
        first, second = self.original.answers
        fake = prove(self.first, A, 0, lambda i: (self.values[i][0], self.data[32*i:32*i+32]))
        impostor = m8.sign_answer(self.first, B[0], 0, first.proofs, B[1])
        for bad in (fake, impostor):
            other = prove(self.first, A, 1, self.values.__getitem__) if bad == impostor else second
            with self.assertRaisesRegex(ValueError, "centile proof"):
                accepted(self.first, replace(self.original, answers=(bad, other)))
        with self.assertRaises(ValueError):
            assemble(self.first, self.data[:-32], self.original.answers)
        with self.assertRaises(ValueError):
            assemble(self.first, baseline.changed(self.data), self.original.answers)

    def test_m8_private_transfer_still_passes_even_on_new_beacon(self):
        # Private traces are transferable, unlike either receipt. No new work.
        with patch.object(m7, "compute_centile", side_effect=AssertionError):
            for draw in (self.first, self.second):
                answers = prove_pair(draw, self.values.__getitem__)
                self.assertTrue(accepted(draw, assemble(draw, self.data, answers)))

    def test_m8_rank_window_solo_and_pair_preference(self):
        cached = self.values.__getitem__
        with self.assertRaisesRegex(ValueError, "outside draw"):
            prove(self.first, C, 0, cached)
        wider = replace(self.first, blocks_after_beacon=1)
        third = prove(wider, C, 0, cached)
        later = assemble(wider, self.data, (third, self.original.answers[1]))
        self.assertTrue(accepted(wider, later))
        with self.assertRaisesRegex(ValueError, "outside draw"):
            accepted(self.first, later)
        same = (self.original.answers[0], prove(self.first, A, 1, cached))
        with self.assertRaisesRegex(ValueError, "distinct"):
            accepted(self.first, replace(self.original, answers=same))
        with self.assertRaisesRegex(ValueError, "outside draw"):
            prove(self.first, OWNER, 1, cached)
        solo = replace(self.first, bootstrap=True, solo=True, ranked=())
        own = tuple(prove(solo, OWNER, s, cached) for s in (0, 1))
        self.assertTrue(accepted(solo, assemble(solo, self.data, own)))
        self.assertTrue(accepted(solo, assemble(solo, self.data, same)))
        self.assertEqual(assemble(solo, self.data, own + self.original.answers), self.original)
        with self.assertRaisesRegex(ValueError, "outside draw"):
            prove(solo, CHALLENGER, 1, cached)
        with self.assertRaisesRegex(ValueError, "Solo requires bootstrap"):
            replace(self.first, solo=True)


def measure():
    def timed(label, call):
        times = []
        for _ in range(3):
            start = perf_counter_ns()
            value = call()
            times.append((perf_counter_ns() - start) / 1e6)
        print(f"{label} median of 3: {median(times):.3f} ms")
        return value

    values = baseline.compute_report()
    root, data = timed("100 point deposit, science excluded", lambda: m8.deposit(key, CHAIN, REQUEST, values))
    draw = make_round(root, 8)
    pair = timed("8 proofs and actor signatures, science excluded", lambda: prove_pair(draw, values.__getitem__))
    receipt = timed("assemble with verification", lambda: assemble(draw, data, pair))
    timed("fresh verification", lambda: accepted(draw, receipt))
    print("bytes: deposit", len(data), "proofs and signatures", sum(len(a.proofs)+len(a.signature) for a in pair),
          "frontier", len(receipt.frontier)*32, "excluding actor IDs, framing and report")


if __name__ == "__main__":
    if sys.argv[1:] == ["--measure"]:
        measure()
    else:
        unittest.main()
