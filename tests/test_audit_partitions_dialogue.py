"""Audit assignments and report releases are checked before any work or signature.

native_audit_partitions.prepare_native_audit turns a gateway's audit assignment into engine
tickets, and native_audit_counts checks their results; gold_audit_dialogue.sign_report_release
signs the release of a report only when both auditors' commitments are valid. These tests
check every refusal and the exact layout of a native audit event.
(Code audit I13: neither module had a direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_audit_partitions_dialogue.py
"""
from base64 import b64encode
from hashlib import sha256
import os
from pathlib import Path
import struct
import sys
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from gold_audit_dialogue import (ASSIGNMENT, commitment_prefix, native_event, release_identity,  # noqa: E402
                                 serialize, sign_report_release)
from native_audit_partitions import native_audit_counts, prepare_native_audit  # noqa: E402
from ticket_intent import _id, _script, audit_challenge  # noqa: E402

G, PARENT, REQUEST = "11" * 32, "22" * 32, "33" * 32
OWNER, FIRST, SECOND = ("0014" + byte * 20 for byte in ("aa", "bb", "cc"))
PROOF = b64encode(b"\x07" * 65).decode()
BASE = 2**66  # The native search domain starts here.


def assignment(**changes):
    value = {"request_id": REQUEST, "slot": 0, "attempt": 0, "target_numerator": "21", "target_denominator": "1",
             "ranges": [{"index": 10 * i + 1, "start": str(BASE + 100 * i), "end": str(BASE + 100 + 100 * i)}
                        for i in range(5)]}
    value.update(changes)
    return value


class Prepare(unittest.TestCase):
    def test_five_ordered_partitions_become_five_tickets(self):
        indices, jobs = prepare_native_audit(assignment())
        self.assertEqual(indices, (1, 11, 21, 31, 41))
        self.assertEqual(len(jobs), 5)
        self.assertEqual(len({job["ticket_id"] for job in jobs}), 5)

    def test_an_audit_seed_changes_every_ticket(self):
        _, plain = prepare_native_audit(assignment())
        _, seeded = prepare_native_audit(assignment(audit_seed="44" * 32))
        for left, right in zip(plain, seeded):
            self.assertNotEqual(left["ticket_id"], right["ticket_id"])
        with self.assertRaises(ValueError):
            prepare_native_audit(assignment(audit_seed="not a hash"))

    def test_refusals(self):
        ranges = assignment()["ranges"]
        cases = {"missing request": {"request_id": None}, "zero request": {"request_id": "0" * 64},
                 "slot 2": {"slot": 2}, "slot bool": {"slot": True}, "attempt": {"attempt": -1},
                 "attempt too big": {"attempt": 1 << 32}, "four parts": {"ranges": ranges[:4]},
                 "not a list": {"ranges": tuple(ranges)},
                 "repeated index": {"ranges": [ranges[0], {**ranges[1], "index": 1}, *ranges[2:]]},
                 "index 100": {"ranges": [*ranges[:4], {**ranges[4], "index": 100}]},
                 "overlap": {"ranges": [ranges[0], {**ranges[1], "start": str(BASE + 50)}, *ranges[2:]]},
                 "empty range": {"ranges": [{**ranges[0], "end": str(BASE)}, *ranges[1:]]},
                 "extra key": {"ranges": [{**ranges[0], "x": 1}, *ranges[1:]]},
                 "number start": {"ranges": [{**ranges[0], "start": BASE}, *ranges[1:]]}}
        for name, changes in cases.items():
            with self.subTest(case=name), self.assertRaises(ValueError):
                prepare_native_audit(assignment(**changes))
        with self.assertRaises(ValueError):
            prepare_native_audit({"slot": 0})
        with self.assertRaises(ValueError):
            prepare_native_audit(assignment(), centiles=6)

    def test_the_merit_21_profile_has_four_parts(self):
        indices, jobs = prepare_native_audit(assignment(ranges=assignment()["ranges"][:4]), centiles=4)
        self.assertEqual(len(jobs), 4)


class Counts(unittest.TestCase):
    def test_refusals_before_reading_reports(self):
        ticket = {"ticket_id": "a" * 64, "start": "1", "end": "2", "threshold_policy": {"sha256": "b" * 64}}
        for tickets, reports in (([ticket] * 4, [{}] * 4), ([ticket] * 5, [{}] * 4), ([ticket] * 5, [{}] * 5)):
            with self.subTest(tickets=len(tickets), reports=len(reports)), self.assertRaises(ValueError):
                native_audit_counts(tickets, reports)
        tickets = [{**ticket, "ticket_id": f"{i:064x}"} for i in range(5)]
        for report in ({"state": "PAUSED"}, {"state": "YIELDED"}, [], {"body": {}}):
            with self.subTest(report=report), self.assertRaises(ValueError):
                native_audit_counts(tickets, [report] * 5)


class Event(unittest.TestCase):
    def test_layout(self):
        event = native_event(REQUEST, PARENT, OWNER, "commit", 1, "ab" * 32, PROOF)
        self.assertEqual(event[:8], bytes(8))
        script = event[8:]
        size, script = script[0], script[1:]
        self.assertEqual(size, len(script))
        self.assertTrue(script.startswith(b"\x6a" + bytes([16]) + b"PGNAUDIT-EVENT-1"))
        message = (b"\x01" + _id(REQUEST) + _id(PARENT) + struct.pack("<BBI", 1, 1, 0) + _script(OWNER)
                   + serialize(bytes(b"\xab" * 32)) + serialize(b"\x07" * 65))
        self.assertTrue(script.endswith(message))

    def test_unknown_action_or_bad_proof(self):
        with self.assertRaises(KeyError):
            native_event(REQUEST, PARENT, OWNER, "reveal_report", 0, "ab", PROOF)
        with self.assertRaises(ValueError):
            native_event(REQUEST, PARENT, OWNER, "commit", 0, "ab", "not base64!")


def sign(text):
    return "S:" + text


def verify(actor, text, proof):
    return proof == b64encode(f"{actor}|{text}".encode()).decode()


def proof_for(actor, text):
    return b64encode(f"{actor}|{text}".encode()).decode()


class Release(unittest.TestCase):
    REPORT = b"computed report bytes"
    ROOT = sha256(REPORT).hexdigest()

    def commitments(self, auditors=(FIRST, SECOND)):
        items = []
        for slot, auditor in enumerate(auditors):
            scope = dict(genesis=G, parent=PARENT, request_id=REQUEST, report_root=self.ROOT,
                         actor_script=auditor, slot=slot, attempt=0)
            body = f"{slot + 1:02x}" * 32
            items.append({"actor": auditor, "body": body,
                          "assign_signature": proof_for(auditor, audit_challenge(**scope, action="assign", body_hex=ASSIGNMENT)),
                          "signature": proof_for(auditor, audit_challenge(**scope, action="commit", body_hex=body))})
        return items

    def state(self, auditors=(FIRST, SECOND), **changes):
        commits = self.commitments(auditors)
        prefix = commitment_prefix(REQUEST, PARENT, auditors, commits)
        value = {"committed": [0, 1], "commitments": commits,
                 "release_id": release_identity(G, PARENT, self.ROOT, prefix)}
        value.update(changes)
        return value

    def release(self, state, auditors=(FIRST, SECOND), report=REPORT, **options):
        return sign_report_release(G, PARENT, REQUEST, self.ROOT, OWNER, report, auditors, state, sign, verify,
                                   **options)

    def test_a_valid_release_is_signed(self):
        answer = self.release(self.state())
        self.assertEqual(answer["body"], self.REPORT.hex())
        self.assertTrue(answer["signature"].startswith("S:") and answer["release_signature"].startswith("S:"))

    def test_refusals(self):
        commits = self.commitments()
        cases = {"one commitment": self.state(committed=[0]), "not a list": self.state(commitments={}),
                 "wrong release id": self.state(release_id="0" * 64),
                 "foreign commitment": self.state(commitments=[{**commits[0], "actor": OWNER}, commits[1]]),
                 "short body": self.state(commitments=[{**commits[0], "body": "ab"}, commits[1]]),
                 "bad commit signature": self.state(commitments=[{**commits[0], "signature": PROOF}, commits[1]]),
                 "bad assign signature": self.state(commitments=[commits[0], {**commits[1], "assign_signature": PROOF}]),
                 "extra key": self.state(commitments=[{**commits[0], "x": 1}, commits[1]])}
        for name, state in cases.items():
            with self.subTest(case=name), self.assertRaises(ValueError):
                self.release(state)
        with self.assertRaises(ValueError):
            self.release(self.state(), report=b"another report")

    def test_auditors_must_be_two_others(self):
        for auditors in ((FIRST, FIRST), (OWNER, SECOND), (FIRST,)):
            with self.subTest(auditors=auditors), self.assertRaises(ValueError):
                self.release(self.state(), auditors=auditors)

    def test_a_batch_release_is_the_owner_twice_at_its_anchor(self):
        anchor = "55" * 32
        state = self.state(auditors=(OWNER, OWNER), batch_anchor=anchor)
        self.assertIn("signature", self.release(state, auditors=(OWNER, OWNER), batch_anchor=anchor))
        with self.assertRaises(ValueError):
            self.release(state, auditors=(OWNER, OWNER), batch_anchor="66" * 32)
        with self.assertRaises(ValueError):
            self.release(self.state(batch_anchor=anchor), batch_anchor=anchor)


if __name__ == "__main__":
    unittest.main(verbosity=1)
