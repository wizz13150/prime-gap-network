"""A miner signs a Gold only after gold_publication.py has rebuilt its challenge.

The gateway hands the miner a scientific work contract; the miner signs it only if every
field matches its own retained report and the challenge is the native preimage. These tests
check the publication quote, the canonical OP_RETURN push reader, the canonical scientific
integers, the Gold candidate, and verified_challenge field by field.
(Code audit I13: gold_publication had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_gold_publication_checks.py
"""
from hashlib import sha256
import os
from pathlib import Path
import struct
import sys
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from gold_publication import (integer, pushed_payload, validate_gold_candidate,  # noqa: E402
                              validate_gold_publication_quote, verified_challenge)
from horizon_gold_proof import compact, push  # noqa: E402
from ticket_intent import _id, scoped_audit_challenge  # noqa: E402

G, PARENT, TICKET, ROOT, REQUEST = "11" * 32, "22" * 32, "33" * 32, "44" * 32, "55" * 32
ACTOR = "0014" + "ab" * 20
POLICY_TAG = b"PGNSCIENCE-POLICY-UNAPPROVED-1"


class Quote(unittest.TestCase):
    def quote(self, **changes):
        value = {"target_numerator": "3", "target_denominator": "4", "header_time": 1_700_000_000}
        value.update(changes)
        return value

    def test_a_good_quote(self):
        self.assertEqual(validate_gold_publication_quote(self.quote()), self.quote())
        self.assertTrue(validate_gold_publication_quote(self.quote(target_numerator="64", target_denominator="1")))

    def test_refusals(self):
        cases = [None, [], {**self.quote(), "x": 1}, {"target_numerator": "3", "target_denominator": "4"},
                 self.quote(header_time=0), self.quote(header_time=2**63), self.quote(header_time=True),
                 self.quote(header_time="1"), self.quote(target_numerator="03"), self.quote(target_numerator="0"),
                 self.quote(target_denominator="0"), self.quote(target_numerator=3), self.quote(target_numerator="-3"),
                 self.quote(target_numerator="123456789"), self.quote(target_numerator="３"),
                 self.quote(target_numerator="65", target_denominator="1"),
                 self.quote(target_numerator="1", target_denominator="3")]
        for value in cases:
            with self.subTest(value=value), self.assertRaises(ValueError):
                validate_gold_publication_quote(value)


class Push(unittest.TestCase):
    def test_every_push_width_round_trips(self):
        for size in (1, 75, 76, 255, 256, 65535, 65536):
            with self.subTest(size=size):
                payload = bytes([7]) * size
                self.assertEqual(pushed_payload(b"\x6a" + push(b"TAG") + push(payload), b"TAG"), payload)

    def test_refusals(self):
        good = b"\x6a" + push(b"TAG") + push(b"abc")
        cases = {"other tag": b"\x6a" + push(b"TAH") + push(b"abc"), "no payload": b"\x6a" + push(b"TAG"),
                 "not op_return": b"\x00" + good[1:], "trailing": good + b"\x00", "short": good[:-1],
                 "pushdata1 for a small push": b"\x6a" + push(b"TAG") + b"\x4c\x03abc",
                 "pushdata2 for a small push": b"\x6a" + push(b"TAG") + b"\x4d\x03\x00abc",
                 "opcode 79": b"\x6a" + push(b"TAG") + b"\x4f", "truncated width": b"\x6a" + push(b"TAG") + b"\x4d\x03"}
        for name, script in cases.items():
            with self.subTest(case=name), self.assertRaises(ValueError):
                pushed_payload(script, b"TAG")


class Integers(unittest.TestCase):
    def test_encoding(self):
        self.assertEqual(integer("0"), b"\x00")
        self.assertEqual(integer("255"), b"\x01\xff")
        self.assertEqual(integer("256"), b"\x02\x01\x00")
        top = str((1 << 256) - 1)
        self.assertEqual(integer(top), b"\x20" + b"\xff" * 32)

    def test_refusals(self):
        for value in ("", "01", "-1", "+1", " 1", "1.0", "１", str(1 << 256), 1, None, "9" * 79):
            with self.subTest(value=value), self.assertRaises(ValueError):
                integer(value)

    def test_candidate(self):
        validate_gold_candidate({"lower_prime": "1000003", "gap": "114"})
        for value in (None, [], {"lower_prime": "7"}, {"lower_prime": "7", "gap": "2", "x": "1"},
                      {"lower_prime": "0", "gap": "2"}, {"lower_prime": "7", "gap": "0"},
                      {"lower_prime": "7", "gap": 2}, {"lower_prime": "07", "gap": "2"}):
            with self.subTest(value=value), self.assertRaises(ValueError):
                validate_gold_candidate(value)


def contract(gold_candidate=None, **changes):
    """A work contract built the way the native gateway builds it."""
    start, end = "1000000", "1100000"
    length = str(int(end) - int(start))
    target = integer("3") + integer("4")
    parameters = bytes(range(88)) + target
    policy = b"PGN/SCIENCE-POLICY/1\0" + struct.pack("<I", 100) + parameters
    script = b"\x6a" + push(POLICY_TAG) + push(policy)
    context = (b"PGN/UNAPPROVED/SCIENTIFIC-WORK/1\0" + _id(G) + bytes.fromhex(TICKET) + integer(start) + integer(length)
               + struct.pack("<I", 100) + bytes.fromhex(ROOT) + parameters)
    identity = sha256(context).digest()
    if gold_candidate is not None:
        identity = sha256(b"PGN/AUDITED-GOLD-WORK/1\0" + identity + integer(gold_candidate["lower_prime"])
                          + integer(gold_candidate["gap"])).digest()
    identity = identity[::-1].hex()
    work = {"genesis": G, "parent": PARENT, "ticket": TICKET, "start": start, "length": length, "request_id": REQUEST,
            "miner_script": ACTOR, "reward_script": ACTOR, "segments": 100, "accepted": False,
            "science_policy_script": script.hex(), "target_numerator": "3", "target_denominator": "4",
            "report_root": ROOT, "work_id": identity, "challenge": scoped_audit_challenge(G, identity, PARENT, ACTOR)}
    if gold_candidate is not None:
        work["gold_candidate"] = gold_candidate
    work.update(changes)
    return work


REPORT = {"computed": {"start": "1000000", "end": "1100000"}, "ticket": TICKET, "request_id": REQUEST}


class Challenge(unittest.TestCase):
    def check(self, work, gold_candidate=None):
        return verified_challenge(work, G, PARENT, ACTOR, REPORT, gold_candidate=gold_candidate)

    def test_the_native_preimage_is_accepted(self):
        self.assertEqual(self.check(contract()), contract()["challenge"])

    def test_an_audited_gold_binds_its_candidate(self):
        candidate = {"lower_prime": "1050011", "gap": "120"}
        self.assertEqual(self.check(contract(candidate), candidate), contract(candidate)["challenge"])
        with self.assertRaises(ValueError):
            self.check(contract(candidate), {"lower_prime": "1050011", "gap": "122"})
        with self.assertRaises(ValueError):
            self.check(contract(), candidate)

    def test_a_candidate_outside_the_owned_work_is_refused(self):
        for lower in ("999999", "1100000"):
            candidate = {"lower_prime": lower, "gap": "120"}
            with self.subTest(lower=lower), self.assertRaises(ValueError):
                self.check(contract(candidate), candidate)

    def test_every_scope_field_must_match_the_report(self):
        changes = {"genesis": "66" * 32, "parent": "66" * 32, "ticket": "66" * 32, "start": "1000001",
                   "length": "99999", "request_id": "66" * 32, "miner_script": "0014" + "cd" * 20,
                   "reward_script": "0014" + "cd" * 20, "segments": 99, "accepted": True}
        for field, value in changes.items():
            with self.subTest(field=field), self.assertRaises(ValueError):
                self.check(contract(**{field: value}))

    def test_the_signed_parts_must_match(self):
        changes = {"work_id": "66" * 32, "challenge": "x", "report_root": "66" * 32,
                   "target_numerator": "5", "header_time": 0}
        for field, value in changes.items():
            with self.subTest(field=field), self.assertRaises(ValueError):
                self.check(contract(**{field: value}))

    def test_the_policy_script_must_be_canonical(self):
        good = bytes.fromhex(contract()["science_policy_script"])
        for script in (good.hex().upper(), (good + b"\x00").hex(), good[:-1].hex(),
                       (b"\x6a" + push(b"OTHER") + good[len(push(POLICY_TAG)) + 1:]).hex()):
            with self.subTest(script=script[:20]), self.assertRaises(ValueError):
                self.check(contract(science_policy_script=script))

    def test_compact_matches_the_integer_prefix(self):
        self.assertEqual(integer(str(1 << 200))[:1], compact(26))


if __name__ == "__main__":
    unittest.main(verbosity=1)
