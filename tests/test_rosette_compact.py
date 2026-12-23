"""A rosette leaves with the short form of its gap certificate, the one Core rebuilds by itself (23 Dec 2026)."""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/engine" / part) for part in ("gold", "runtime_host")] + [str(ROOT / "src/protocol")]
from gold_audit_proof import compact_gap_proof  # noqa: E402
from horizon_gold_proof import compact  # noqa: E402
from horizon_gold_publications import Reader  # noqa: E402

LOWER, GAP = 1425172824437699411, 1476  # a known maximal gap
PRIMES = 2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37


def integer(value):
    raw = value.to_bytes((value.bit_length() + 7) // 8, "big")
    return compact(len(raw)) + raw


def proof(replace=None):
    """The long form, as the builder writes it: each number of the gap with its witness."""
    ends = compact(1) + integer(LOWER) + compact(1) + integer(2) + compact(1) + integer(3) + b"\1" + compact(0)
    raw = b"PGN certified gap V1\0" + integer(LOWER) + integer(GAP) + ends + ends + compact(GAP - 1)
    for index in range(GAP - 1):
        number = LOWER + 1 + index
        kind, value = next(((0, prime) for prime in PRIMES if number % prime == 0), (1, 2))
        if replace and index in replace:
            kind, value = replace[index]
        raw += bytes([kind]) + integer(value)
    return raw


def expand(short):
    """What Core does when it reads the short form (decodeCompactCertifiedGap)."""
    reader = Reader(short)
    assert reader.take(21) == b"PGN certified gap V2\0"
    lower, gap = reader.integer(), reader.integer()
    for _ in range(2):
        for _ in range(reader.count()):
            reader.integer()
            for _ in range(reader.count()):
                reader.integer(), reader.count(), reader.integer()
                if reader.take(1)[0]:
                    reader.count()
    head, count = short[21:reader.at], reader.count()
    witnesses = [next(((0, p) for p in PRIMES if (lower + 1 + i) % p == 0), (1, 2)) for i in range(count)]
    index = 0
    for _ in range(reader.count()):
        index += reader.count()
        witness = reader.take(1)[0], reader.integer()
        assert witness != witnesses[index - 1], "Core refuses a witness it knew"
        witnesses[index - 1] = witness
    reader.end()
    return b"PGN certified gap V1\0" + head + compact(count) + b"".join(bytes([k]) + integer(v) for k, v in witnesses)


class CompactProof(unittest.TestCase):
    def test_nothing_is_lost(self):
        whole = proof()
        short = compact_gap_proof(whole)
        self.assertEqual(expand(short), whole)
        self.assertLess(len(short), 100)
        self.assertGreater(len(whole), 4400)

    def test_a_witness_core_cannot_guess_is_written(self):
        whole = proof({0: (0, 41), 700: (1, 5), GAP - 2: (0, 1009)})
        short = compact_gap_proof(whole)
        self.assertEqual(expand(short), whole)
        self.assertLess(len(short), 120)

    def test_short_or_unreadable_proofs_leave_as_they_are(self):
        whole = proof()
        for raw in (compact_gap_proof(whole), whole[:-1], whole + b"\0", b"\xaa" * 40, b""):
            self.assertEqual(compact_gap_proof(raw), raw)


if __name__ == "__main__":
    unittest.main()
