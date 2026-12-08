"""The signed challenge builders of ticket_intent.py serialize exactly as Core does.

Every ticket, report and audit signature covers bytes built here. A wrong length
prefix or a non-canonical value would make a node sign something the Core rejects,
or accept a proposal the Core never made. These tests pin the encodings (identity
byte order, compact sizes at their boundaries, the tagged hash), the strict refusals,
and the parser of the two signed audit quotes.
(Code audit I13: ticket_intent had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_ticket_intent.py
"""
from hashlib import sha256
import os
from pathlib import Path
import struct
import sys
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE)]

import ticket_intent as ti  # noqa: E402
from ticket_intent import CHALLENGE_TAG, _id, _script, _tagged_hash  # noqa: E402

G, A, R, P = "11" * 32, "22" * 32, "33" * 32, "44" * 32
MINER = "0014" + "ab" * 20
REWARD = "0014" + "cd" * 20


class Encodings(unittest.TestCase):
    def test_identity_is_reversed_bytes(self):
        value = "".join(f"{index:02x}" for index in range(1, 33))
        self.assertEqual(_id(value), bytes(range(32, 0, -1)))

    def test_identity_refusals(self):
        for value in ("0" * 64, "ab" * 31, "AB" * 32, "ab" * 32 + "\n", " " + "ab" * 32, "g" * 64, 5, None, b"ab" * 32):
            with self.subTest(value=value), self.assertRaises(ValueError):
                _id(value)

    def test_compact_sizes_at_their_boundaries(self):
        cases = {1: b"\x01", 252: b"\xfc", 253: b"\xfd\xfd\x00", 0xffff: b"\xfd\xff\xff",
                 0x10000: b"\xfe\x00\x00\x01\x00"}
        for length, prefix in cases.items():
            with self.subTest(length=length):
                encoded = _script("ab" * length)
                self.assertEqual(encoded[:len(prefix)], prefix)
                self.assertEqual(len(encoded), len(prefix) + length)

    def test_empty_script_is_refused(self):
        # HEX needs at least one byte: an empty script is never a signing or reward script.
        with self.assertRaises(ValueError):
            _script("")

    def test_script_refusals(self):
        for value in ("a", "AB", "ab ", "0x14", "zz", 5, None, "ab" * (1024 * 1024 + 1)):
            with self.subTest(value=str(value)[:12]), self.assertRaises(ValueError):
                _script(value)

    def test_tagged_hash_is_core_hashwriter(self):
        tag = sha256(b"PGN/TEST").digest()
        expected = sha256(sha256(tag + tag + b"data").digest()).digest()[::-1].hex()
        self.assertEqual(_tagged_hash("PGN/TEST", b"data"), expected)

    def test_scoped_challenge_binds_each_part(self):
        base = ti.scoped_audit_challenge(G, A, P, MINER)
        self.assertTrue(base.startswith(CHALLENGE_TAG + ":"))
        for args in ((R, A, P, MINER), (G, R, P, MINER), (G, A, R, MINER), (G, A, P, REWARD)):
            with self.subTest(args=args):
                self.assertNotEqual(ti.scoped_audit_challenge(*args), base)


def quote(nonce, signature):
    size = len(signature)
    prefix = bytes([size]) if size < 253 else b"\xfd" + struct.pack("<H", size)
    return nonce + prefix + signature


class AuditSeed(unittest.TestCase):
    N1, N2 = b"\xab" * 32, b"\xcd" * 32  # letters in hex, so an upper-case copy really differs

    def seed(self, wire):
        return ti.genesis_audit_seed(G, A, R, wire.hex())

    def test_two_quotes_give_a_seed(self):
        seed = self.seed(quote(self.N1, b"\x05" * 65) + quote(self.N2, b"\x06" * 65))
        expected = _tagged_hash("PGN/GENESIS-AUDIT-SEED/1", _id(G) + _id(A) + _id(R) + self.N1 + self.N2)
        self.assertEqual(seed, expected)

    def test_the_signatures_do_not_change_the_seed(self):
        one = self.seed(quote(self.N1, b"\x05" * 65) + quote(self.N2, b"\x06" * 65))
        two = self.seed(quote(self.N1, b"\x07" * 70) + quote(self.N2, b"\x08" * 64))
        self.assertEqual(one, two)

    def test_long_signatures_use_the_canonical_prefix(self):
        long = b"\x05" * 300
        self.assertTrue(self.seed(quote(self.N1, long) + quote(self.N2, b"\x06" * 65)))
        noncanonical = self.N1 + b"\xfd" + struct.pack("<H", 65) + b"\x05" * 65 + quote(self.N2, b"\x06" * 65)
        with self.assertRaises(ValueError):
            self.seed(noncanonical)

    def test_refusals(self):
        good = quote(self.N1, b"\x05" * 65) + quote(self.N2, b"\x06" * 65)
        cases = {"same nonce": quote(self.N1, b"\x05" * 65) + quote(self.N1, b"\x06" * 65),
                 "zero nonce": quote(bytes(32), b"\x05" * 65) + quote(self.N2, b"\x06" * 65),
                 "trailing byte": good + b"\x00",
                 "one quote": quote(self.N1, b"\x05" * 120),
                 "empty signature": quote(self.N1, b"") + quote(self.N2, b"\x06" * 65) + b"\x00" * 10,
                 "size 254": self.N1 + b"\xfe" + b"\x00" * 80 + quote(self.N2, b"\x06" * 65),
                 "truncated": good[:-1]}
        for name, wire in cases.items():
            with self.subTest(case=name), self.assertRaises(ValueError):
                self.seed(wire)

    def test_text_refusals(self):
        good = (quote(self.N1, b"\x05" * 65) + quote(self.N2, b"\x06" * 65)).hex()
        for text in (good.upper(), good[:2] + " " + good[2:], "ab" * 67, "ab" * 1025, 5):
            with self.subTest(text=str(text)[:16]), self.assertRaises(ValueError):
                ti.genesis_audit_seed(G, A, R, text)


def ticket_proposal(timed):
    version = 2 if timed else 1
    lease = ti.TICKET_SECONDS if timed else 0
    payload = _id(G) + _id(A) + struct.pack("<i", 7) + _script(MINER) + _script(REWARD)
    if timed:
        payload += struct.pack("<I", lease)
    request = _tagged_hash(f"PGN/UNAPPROVED/TICKET-REQUEST/{version}", payload)
    challenge = CHALLENGE_TAG + ":" + _tagged_hash(CHALLENGE_TAG, _id(G) + _id(request) + _id(A) + _script(MINER))
    return {"schema": "PGN_TICKET_REQUEST_RPC_V2", "genesis": G, "anchor": A, "anchor_height": 7,
            "miner_script": MINER, "reward_script": REWARD, "request_body_version": version,
            "deadline_clock": "median_chain_time" if timed else "ledger_height", "lease_seconds": lease,
            "request_id": request, "challenge": challenge}


class TicketChallenge(unittest.TestCase):
    def validate(self, proposal, timed=True, height=7):
        return ti.validate_ticket_challenge(proposal, genesis=G, anchor=A, anchor_height=height,
                                            miner_script=MINER, reward_script=REWARD, timed_lease=timed)

    def test_both_lease_policies(self):
        for timed in (True, False):
            with self.subTest(timed=timed):
                proposal = ticket_proposal(timed)
                intent = self.validate(proposal, timed)
                self.assertEqual((intent.request_id, intent.challenge), (proposal["request_id"], proposal["challenge"]))

    def test_every_local_field_must_match_with_its_type(self):
        changes = {"schema": "PGN_TICKET_REQUEST_RPC_V1", "genesis": R, "anchor": R, "anchor_height": 8,
                   "miner_script": REWARD, "reward_script": MINER, "request_body_version": 1,
                   "deadline_clock": "ledger_height", "lease_seconds": 0}
        for field, value in changes.items():
            with self.subTest(field=field), self.assertRaises(ValueError):
                self.validate({**ticket_proposal(True), field: value})
        for field, value in (("anchor_height", 7.0), ("anchor_height", True), ("request_body_version", 2.0),
                             ("lease_seconds", float(ti.TICKET_SECONDS))):
            with self.subTest(field=field, value=value), self.assertRaises(ValueError):
                self.validate({**ticket_proposal(True), field: value})

    def test_signed_or_forged_proposals_are_refused(self):
        for proposal in ({**ticket_proposal(True), "envelope": {}},
                         {**ticket_proposal(True), "request_id": R},
                         {**ticket_proposal(True), "challenge": CHALLENGE_TAG + ":" + R},
                         [ticket_proposal(True)], None):
            with self.subTest(proposal=type(proposal).__name__), self.assertRaises(ValueError):
                self.validate(proposal)

    def test_local_parameters_are_checked(self):
        for height in (-1, 0x8000_0000, True, "7"):
            with self.subTest(height=height), self.assertRaises(ValueError):
                self.validate(ticket_proposal(True), height=height)
        with self.assertRaises(ValueError):
            ti.validate_ticket_challenge(ticket_proposal(True), genesis=G, anchor=A, anchor_height=7,
                                         miner_script=MINER, reward_script=REWARD, timed_lease=1)


class ReportChallenge(unittest.TestCase):
    TICKET = "55" * 32

    def proposal(self):
        report_id = _tagged_hash("PGN/REPORT-COMMITMENT/1", _id(G) + _id(R) + _id(self.TICKET)[::-1] + _id(P))
        challenge = CHALLENGE_TAG + ":" + _tagged_hash(CHALLENGE_TAG, _id(G) + _id(report_id) + _id(A) + _script(MINER))
        return {"genesis": G, "parent": A, "request_id": R, "ticket": self.TICKET, "report_root": P,
                "accepted": False, "report_id": report_id, "challenge": challenge}

    def validate(self, proposal):
        return ti.validate_report_challenge(proposal, genesis=G, parent=A, request_id=R, ticket=self.TICKET,
                                            report_root=P, miner_script=MINER)

    def test_a_matching_report(self):
        proposal = self.proposal()
        self.assertEqual(self.validate(proposal).report_id, proposal["report_id"])

    def test_refusals(self):
        for changes in ({"accepted": True}, {"accepted": 0}, {"envelope": {}}, {"parent": R}, {"ticket": R},
                        {"report_root": R}, {"report_id": R}, {"challenge": "x"}):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                self.validate({**self.proposal(), **changes})


class AuditEvent(unittest.TestCase):
    def challenge(self, **changes):
        arguments = dict(genesis=G, parent=A, request_id=R, report_root=P, actor_script=MINER,
                         action="reveal", slot=1, attempt=0, body_hex="ab")
        arguments.update(changes)
        return ti.audit_challenge(**arguments)

    def test_each_scope_part_changes_the_challenge(self):
        base = self.challenge()
        for changes in ({"action": "assign"}, {"slot": 0}, {"attempt": 1}, {"body_hex": "ac"}, {"parent": R}):
            with self.subTest(changes=changes):
                self.assertNotEqual(self.challenge(**changes), base)

    def test_refusals(self):
        for changes in ({"action": "other"}, {"slot": 2}, {"slot": True}, {"attempt": -1}, {"attempt": 1 << 32},
                        {"action": "reveal_report", "slot": 1}, {"action": "reveal_report", "attempt": 1},
                        {"body_hex": ""}, {"body_hex": "ab" * 65537}, {"action": "commit", "body_hex": "ab"},
                        {"body_hex": 5}):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                self.challenge(**changes)

    def test_a_commit_is_one_hash(self):
        self.assertTrue(self.challenge(action="commit", body_hex="ab" * 32))


class TicketAssignment(unittest.TestCase):
    def test_the_generation_must_be_exact(self):
        arguments = (G, A, R, 5, MINER, REWARD)
        self.assertTrue(ti.assigned_ticket_challenge(*arguments, "ab" * 16, 100))
        for generation in ("ab" * 15, "AB" * 16, "ab" * 17, 5):
            with self.subTest(generation=generation), self.assertRaises(ValueError):
                ti.assigned_ticket_challenge(*arguments, generation, 100)

    def test_the_issuer_signs_and_the_owner_is_bound(self):
        base = ti.assigned_ticket_challenge(G, A, R, 5, MINER, REWARD, "ab" * 16, 100)
        self.assertNotEqual(base, ti.assigned_ticket_challenge(G, A, R, 5, REWARD, REWARD, "ab" * 16, 100))
        self.assertNotEqual(base, ti.assigned_ticket_challenge(G, A, R, 5, MINER, REWARD, "ab" * 16, 101))
        self.assertNotEqual(base, ti.assigned_ticket_challenge(G, A, R, 6, MINER, REWARD, "ab" * 16, 100))

    def test_early_ticket_versions_differ(self):
        self.assertNotEqual(ti.early_ticket_challenge(G, A, 0, P, MINER),
                            ti.early_ticket_challenge(G, A, 0, P, MINER, issuer=REWARD))

    def test_nonce_slots(self):
        self.assertNotEqual(ti.genesis_audit_nonce_challenge(G, A, R, 0, P, MINER),
                            ti.genesis_audit_nonce_challenge(G, A, R, 1, P, MINER))
        for slot in (2, -1, True, "0"):
            with self.subTest(slot=slot), self.assertRaises(ValueError):
                ti.genesis_audit_nonce_challenge(G, A, R, slot, P, MINER)


if __name__ == "__main__":
    unittest.main(verbosity=1)
