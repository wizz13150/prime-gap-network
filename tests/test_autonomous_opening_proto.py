"""M7. Pure Python. From tests/ run unittest or python test_autonomous_opening_proto.py --measure."""
from dataclasses import replace
from hashlib import sha256
from pathlib import Path
from statistics import median
import sys
from time import perf_counter_ns
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / sub) for sub in (
    "src/engine/gold", "src/engine/runtime_host", "src/protocol",
    "wallet/riecoin-core-upstream-v2606/test/functional")]
from test_framework.key import compute_xonly_pubkey, sign_schnorr, verify_schnorr  # noqa: E402
import autonomous_opening_proto as a2  # noqa: E402
from gold_audit_proof import CountCommitment, GoldReport, _leaf, verify_count_opening  # noqa: E402
from gold_chain_rules import open_audit_seed  # noqa: E402
from report_commitment import audit_partitions  # noqa: E402

CHAIN, REQUEST, OWNER = "a1" * 32, "b2" * 32, "0014" + "11" * 20
# Short interval around the known gap from test_gold_survives_expiry.py.
START, WIDTH = 150069200667692740981, 2048
END = START + 100 * WIDTH
# Fixed positive-count fixture. This beacon samples the centile owning that gap.
BEACON = (15).to_bytes(32, "big").hex()


def signer(label):
    # Synthetic test identities only. No wallet, signer process or native library.
    scalar = sha256(b"M7/" + label).digest()
    script = "5120" + compute_xonly_pubkey(scalar)[0].hex()
    return script, lambda message: sign_schnorr(scalar, message)


def verify(actor, signature, message):
    return actor.startswith("5120") and verify_schnorr(bytes.fromhex(actor[4:]), signature, message)


A, B, C = (signer(name) for name in (b"A", b"B", b"C"))


def compute_report():
    return tuple(a2.compute_centile(START, END, i) for i in range(100))


def anchored(values):
    root, data = a2.deposit(CHAIN, REQUEST, values)
    # The report is an authenticated input, not supplied by the assembler.
    report = GoldReport(CHAIN, REQUEST, 1, 1, OWNER, root, "12" * 32)
    return a2.Draw(report, BEACON, (A[0], B[0])), data


def recompute(draw):
    # The auditor has neither the owner's samples nor the owner's signer.
    return tuple(tuple(a2.compute_centile(START, END, i) for i in indices) for indices in draw.partitions)


def exchange(draw, answers, signers=(A, B)):
    pairs = [a2.seal(draw, slot, answers[slot], actor[1]) for slot, actor in enumerate(signers)]
    frozen = a2.freeze(draw, (item[0] for item in pairs), verify)
    reveals = tuple(a2.reveal(draw, s, item[1], frozen, verify) for s, item in enumerate(pairs))
    return frozen, reveals


def changed(data):
    return bytes([data[0] ^ 1]) + data[1:]


def guesses(leaf, index, trace):
    # Exhaust even the loose upper bound of one owned lower prime per integer.
    return [n for n in range(WIDTH + 1)
            if _leaf(CHAIN, REQUEST, index, str(n), trace.hex()) == leaf]


class AutonomousOpeningTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.values = compute_report()
        cls.draw, cls.data = anchored(cls.values)
        cls.answers = recompute(cls.draw)
        cls.frozen, cls.reveals = exchange(cls.draw, cls.answers)
        cls.receipt = a2.assemble(cls.draw, cls.data, cls.frozen, cls.reveals, verify)

    def test_science_and_crossing_gap(self):
        self.assertEqual(self.values[0][0], 1)
        self.assertEqual(sum(n for n, _ in self.values), 1)
        self.assertEqual(a2._next_prime(START + 1), START + 1366)
        # With narrower centiles the upper prime crosses a boundary. Count once.
        self.assertEqual(a2.compute_centile(START, START + 102400, 0)[0], 1)
        self.assertEqual(a2.compute_centile(START, START + 102400, 1)[0], 0)
        with self.assertRaises(ValueError):
            a2.compute_centile(a2._MR_LIMIT - 50, a2._MR_LIMIT + 50, 0)

    def test_public_tree_matches_original_and_draw(self):
        owner = CountCommitment(CHAIN, REQUEST, [str(n) for n, _ in self.values],
                                salts=[trace.hex() for _, trace in self.values])
        self.assertEqual(len(self.data), 3200)
        self.assertEqual(owner.root, self.draw.report.count_root)
        public = a2._PublicTree(self.draw.report, self.data)
        self.assertFalse(hasattr(public, "salts"))
        for beacon in (BEACON, "c3" * 32, "42" * 32):
            draw = replace(self.draw, beacon=beacon)
            seed = open_audit_seed(CHAIN, beacon, REQUEST, draw.report.identity[::-1].hex())
            parts = audit_partitions(bytes.fromhex(owner.root)[::-1].hex(), seed, centiles=4)
            self.assertEqual(draw.partitions, parts)
            self.assertEqual(len(set(parts[0] + parts[1])), 8)
            self.assertEqual(public.open_sample(parts), owner.open_sample(parts))
            expected = verify_count_opening(owner.root, parts, public.open_sample(parts))
            for group, hashes in zip(parts, expected, strict=True):
                self.assertEqual(hashes, tuple(self.data[32*i:32*i+32] for i in group))
        self.assertEqual(self.draw.partitions, ((0, 67, 71, 97), (7, 33, 44, 62)))

    def test_owner_gone_two_independent_assemblers(self):
        # From here there is no computation, signature or owner-side tree.
        with patch.object(a2, "compute_centile", side_effect=AssertionError), \
             patch.object(CountCommitment, "__init__", side_effect=AssertionError):
            replica = a2.assemble(self.draw, bytes(bytearray(self.data)), self.frozen, self.reveals, verify)
            self.assertEqual(replica, self.receipt)
            self.assertTrue(a2.verify_receipt(self.draw, self.frozen, replica, verify))

    def test_deposit_incomplete_or_forged_even_outside_sample(self):
        bad = self.data[:32] + changed(self.data[32:])  # centile 1 is not sampled
        for data in (self.data[:-32], self.data + bytes(32), changed(self.data), bad):
            with self.subTest(length=len(data)), self.assertRaisesRegex(ValueError, "[Dd]eposit"):
                a2.assemble(self.draw, data, self.frozen, self.reveals, verify)
        with self.assertRaises(ValueError):
            a2.deposit(CHAIN, REQUEST, self.values[:-1])

    def test_exhaustive_count_dictionary_and_positive_control(self):
        for index in self.draw.partitions[0] + self.draw.partitions[1]:
            leaf = self.data[32*index:32*index+32]
            count, trace = self.values[index]
            with self.subTest(index=index):
                # Public inputs alone: trying every count with a public salt fails.
                self.assertEqual(guesses(leaf, index, bytes(32)), [])
                self.assertEqual(guesses(leaf, index, leaf), [])
                # With a known trace the exact same dictionary succeeds.
                self.assertEqual(guesses(leaf, index, trace), [count])
                naive = _leaf(CHAIN, REQUEST, index, str(count), bytes(32).hex())
                self.assertEqual(guesses(naive, index, bytes(32)), [count])

    def test_even_correct_counts_plus_copied_leaves_do_not_open(self):
        copied = tuple((self.values[i][0], self.data[32*i:32*i+32]) for i in self.draw.partitions[0])
        frozen, reveals = exchange(self.draw, (copied, self.answers[1]))
        with self.assertRaisesRegex(ValueError, "sampled leaf"):
            a2.assemble(self.draw, self.data, frozen, reveals, verify)

    def test_seal_order_identity_and_beacon(self):
        first, second = self.frozen[:a2.SEAL_SIZE], self.frozen[a2.SEAL_SIZE:]
        with self.assertRaises(ValueError):
            a2.reveal(self.draw, 0, self.reveals[0], first, verify)
        for seals in ((first,), (first, first), (second, first), (first, changed(second))):
            with self.assertRaises(ValueError):
                a2.freeze(self.draw, seals, verify)
        for draw in (replace(self.draw, actors=(C[0], B[0])), replace(self.draw, beacon="31"*32),
                     replace(self.draw, report=replace(self.draw.report, owner=C[0]))):
            with self.assertRaisesRegex(ValueError, "signature"):
                a2.verify_receipt(draw, self.frozen, self.receipt, verify)

    def test_copy_other_slot_or_resign_its_values(self):
        with self.assertRaisesRegex(ValueError, "prior seal"):
            a2.assemble(self.draw, self.data, self.frozen, self.reveals[::-1], verify)
        frozen, reveals = exchange(self.draw, (self.answers[0], self.answers[0]))
        with self.assertRaisesRegex(ValueError, "sampled leaf"):
            a2.assemble(self.draw, self.data, frozen, reveals, verify)

    def test_wrong_count_changed_seal_or_forged_proof(self):
        slot = self.answers[0]
        frozen, reveals = exchange(self.draw, (((0, slot[0][1]), *slot[1:]), self.answers[1]))
        with self.assertRaisesRegex(ValueError, "sampled leaf"):
            a2.assemble(self.draw, self.data, frozen, reveals, verify)
        for receipt in (changed(self.receipt), self.receipt[:-1], self.receipt + bytes(32),
                        self.receipt[:-32] + changed(self.receipt[-32:])):
            with self.assertRaises(ValueError):
                a2.verify_receipt(self.draw, self.frozen, receipt, verify)

    def test_counterexample_same_slot_witness_can_be_resigned_after_disclosure(self):
        # C is assigned A's former slot. C has only the previously PUBLIC receipt.
        # Direct replay fails, but a fresh pair of seals over copied data passes.
        new = replace(self.draw, actors=(C[0], B[0]))
        with self.assertRaises(ValueError):
            a2.verify_receipt(new, self.frozen, self.receipt, verify)
        copied = tuple(a2.disclosed_samples(self.receipt[i:i+a2.REVEAL_SIZE]) for i in (0, a2.REVEAL_SIZE))
        with patch.object(a2, "compute_centile", side_effect=AssertionError):
            frozen, reveals = exchange(new, copied, (C, B))
            receipt = a2.assemble(new, self.data, frozen, reveals, verify)
            self.assertTrue(a2.verify_receipt(new, frozen, receipt, verify))
            with self.assertRaises(ValueError):
                a2.verify_receipt(self.draw, self.frozen, receipt, verify)

    def test_counterexample_new_beacon_can_reuse_a_different_actors_reveals(self):
        # Same report, different next beacon. C and A each receive one centile
        # from B's old slot. Both sign fresh seals with new nonces.
        new = replace(self.draw, beacon=(5).to_bytes(32, "big").hex(), actors=(C[0], A[0]))
        public = dict(zip(self.draw.partitions[1], a2.disclosed_samples(self.reveals[1]), strict=True))
        self.assertEqual([set(group).intersection(public) for group in new.partitions], [{44}, {62}])
        with self.assertRaises(ValueError):
            a2.verify_receipt(new, self.frozen, self.receipt, verify)
        with patch.object(a2, "compute_centile", wraps=a2.compute_centile) as calculate:
            answers = tuple(tuple(public[i] if i in public else calculate(START, END, i)
                                  for i in group) for group in new.partitions)
            frozen, reveals = exchange(new, answers, (C, A))
            receipt = a2.assemble(new, self.data, frozen, reveals, verify)
            self.assertTrue(a2.verify_receipt(new, frozen, receipt, verify))
            self.assertEqual(calculate.call_count, 6)

    def test_counterexample_low_information_trace(self):
        # Entirely inside the known 1366-gap. This deliberately tiny interval
        # demonstrates why 256 hash bits do not imply 256 bits of uncertainty.
        lo, hi = START + 1, START + 1001
        draw, data = anchored(a2.compute_centile(lo, hi, i) for i in range(100))
        with patch.object(a2, "_next_prime", side_effect=AssertionError):
            def empty_guess(i):
                bounds = a2._pair(lo + i * 10, lo + (i + 1) * 10)
                return 0, sha256(b"PGN/A2/ALL-GAPS/1\0" + bounds).digest()

            guessed = tuple(tuple(empty_guess(i) for i in group) for group in draw.partitions)
            frozen, reveals = exchange(draw, guessed)
            receipt = a2.assemble(draw, data, frozen, reveals, verify)
            self.assertTrue(a2.verify_receipt(draw, frozen, receipt, verify))

    def test_counterexample_pre_beacon_cache_even_with_perfect_freeze(self):
        # Nothing needs to leak publicly. A third party can supply the preimages
        # privately, before either actor signs. Knowledge does not imply execution.
        cached = tuple(tuple(self.values[i] for i in indices) for indices in self.draw.partitions)
        with patch.object(a2, "compute_centile", side_effect=AssertionError):
            frozen, reveals = exchange(self.draw, cached)
            receipt = a2.assemble(self.draw, self.data, frozen, reveals, verify)
            self.assertTrue(a2.verify_receipt(self.draw, frozen, receipt, verify))


def measure():
    """Sequential timings, in milliseconds. No timing threshold in the tests."""
    def timed(label, call, repetitions=9):
        elapsed = []
        for _ in range(repetitions):
            start = perf_counter_ns()
            result = call()
            elapsed.append((perf_counter_ns() - start) / 1e6)
        print(f"{label} median of {repetitions}: {median(elapsed):.3f} ms")
        return result

    values = timed("100 reference centiles", compute_report, 3)
    draw, data = timed("deposit and report", lambda: anchored(values))
    answers = timed("8 independently recomputed centiles", lambda: recompute(draw), 5)
    frozen, reveals = timed("seal, freeze and reveal", lambda: exchange(draw, answers))
    receipt = timed("assemble incl. verify", lambda: a2.assemble(draw, data, frozen, reveals, verify))
    timed("verify receipt alone", lambda: a2.verify_receipt(draw, frozen, receipt, verify))
    print("positions", END-START, "centiles", draw.partitions)
    print("bytes: deposit", len(data), "seals", len(frozen), "reveals", sum(map(len, reveals)),
          "receipt incl. reveals", len(receipt), "receipt plus seals", len(frozen) + len(receipt))


if __name__ == "__main__":
    if sys.argv[1:] == ["--measure"]:
        measure()
    else:
        unittest.main()
