"""A late audit challenge request is refused before any Core call when its fields are wrong.

/v1/late-audit-challenge is reached by other nodes. LateAuditChallenge.late_audit_challenge
must check the shape of the request, the challenger and the owner's authorization first,
and answer InvalidScope (HTTP 400) for anything malformed, without asking the Core or
touching the database. These tests send it every malformed shape with a Core that fails
the test if it is called. They also check the operator distinctness rule.
(Code audit I13: late_audit_challenge had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_late_audit_challenge_fields.py
"""
from base64 import b64encode
import os
from pathlib import Path
import sys
import tempfile
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from late_audit_challenge import LateAuditChallenge, offer_authorization  # noqa: E402
from light_gateway import InvalidScope  # noqa: E402

GENESIS, HEAD = "11" * 32, "22" * 32
OWNER = "0014" + "ab" * 20
CHALLENGER = "0014" + "cd" * 20
SIGNATURE = b64encode(b"\x01" * 65).decode()


class NoCore:
    def call(self, method, params):
        raise AssertionError(f"The Core was asked {method} for a request that should have been refused")


class Authority:
    chain = GENESIS
    script = CHALLENGER
    rpc = NoCore()

    def __init__(self, accept=True):
        self.accept = accept
        self.verified = []

    def verify(self, actor, signature, message):
        self.verified.append((actor, signature, message))
        return self.accept


class Epoch:
    genesis = GENESIS
    issuers = (OWNER, CHALLENGER)


class Broker:
    issuer = CHALLENGER
    mirror_pledge = None
    mirror_report = None

    def __init__(self, database):
        self.store = type("Store", (), {"database": database})()


def offer(**changes):
    value = {"kind": "offer", "head_hash": HEAD, "owner": OWNER, "challenger": CHALLENGER,
             "lease": "00" * 40, "authorization": SIGNATURE}
    value.update(changes)
    return value


def ack(**changes):
    value = {"kind": "ack", "head_hash": HEAD, "owner": OWNER, "challenger": CHALLENGER, "lease": "00" * 40,
             "request": "33" * 32, "count_root": "44" * 32, "scientific_root": "55" * 32, "ack": SIGNATURE}
    value.update(changes)
    return value


class Fields(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.authority = Authority()
        self.challenge = LateAuditChallenge(Epoch(), self.authority, Broker(str(Path(folder.name) / "broker.sqlite")))

    def refused(self, payload):
        with self.assertRaises(InvalidScope):
            self.challenge.late_audit_challenge(payload)

    def test_not_a_request(self):
        for payload in (None, [], "offer", {"kind": "offer"}, {"kind": "other"}, {"kind": ["offer"]}, {}):
            with self.subTest(payload=payload):
                self.refused(payload)

    def test_missing_or_extra_fields(self):
        for build in (offer, ack):
            for key in build():
                if key == "kind":
                    continue
                with self.subTest(kind=build.__name__, missing=key):
                    payload = build()
                    del payload[key]
                    self.refused(payload)
            with self.subTest(kind=build.__name__, extra=True):
                self.refused(build(extra=1))
        # An offer carrying ack fields, and the reverse.
        self.refused({**offer(), "ack": SIGNATURE})
        self.refused({**ack(), "authorization": SIGNATURE})

    def test_the_head_must_be_a_hash(self):
        for head in ("0" * 64, "22" * 31, ("ab" * 32).upper(), 5, None):
            with self.subTest(head=head):
                self.refused(offer(head_hash=head))

    def test_owner_and_lease_types(self):
        for changes in ({"owner": 5}, {"owner": None}, {"lease": 5}, {"lease": "00" * 1537}):
            with self.subTest(changes=changes):
                self.refused(offer(**changes))
                self.refused(ack(**changes))

    def test_only_this_node_as_a_separate_challenger(self):
        self.refused(offer(challenger=OWNER))
        self.refused(offer(challenger="0014" + "ee" * 20))
        self.refused(offer(owner=CHALLENGER))
        self.refused(ack(owner=CHALLENGER))

    def test_the_offer_needs_a_canonical_authorization(self):
        for signature in ("", "!", "AAA", SIGNATURE + "=", 5, "x" * 2049):
            with self.subTest(signature=signature):
                self.refused(offer(authorization=signature))
        self.assertEqual(self.authority.verified, [])

    def test_the_owner_must_be_a_script(self):
        self.refused(offer(owner="not hex"))

    def test_the_owner_must_have_signed_this_exact_offer(self):
        self.authority.accept = False
        self.refused(offer())
        (actor, signature, message), = self.authority.verified
        self.assertEqual((actor, signature), (OWNER, SIGNATURE))
        self.assertEqual(message, offer_authorization(GENESIS, offer()))

    def test_the_authorization_covers_head_owner_challenger_and_lease(self):
        base = offer_authorization(GENESIS, offer())
        for changes in ({"head_hash": "66" * 32}, {"challenger": OWNER}, {"lease": "01" * 40}):
            with self.subTest(changes=changes):
                self.assertNotEqual(offer_authorization(GENESIS, offer(**changes)), base)
        # The authorization itself is not part of what it signs.
        self.assertEqual(offer_authorization(GENESIS, offer(authorization="other")), base)


class Operators(unittest.TestCase):
    def test_distinct_operators(self):
        distinct = LateAuditChallenge._distinct_operators
        self.assertTrue(distinct(("11" * 32, "22" * 32)))
        for operators in (None, ("11" * 32, "11" * 32), ("0" * 64, "22" * 32), ("11" * 32, None),
                          ("11" * 32, "xyz"), (("ab" * 32).upper(), "22" * 32)):
            with self.subTest(operators=operators):
                self.assertFalse(distinct(operators))


class Construction(unittest.TestCase):
    def test_only_an_issuer_without_mirrors_can_hold_late_challenges(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        database = str(Path(folder.name) / "broker.sqlite")
        cases = {"other chain": (type("A", (Authority,), {"chain": "99" * 32}), Broker),
                 "not an issuer": (type("A", (Authority,), {"script": "0014" + "ee" * 20}), Broker),
                 "other broker": (Authority, type("B", (Broker,), {"issuer": OWNER})),
                 "mirrored pledge": (Authority, type("B", (Broker,), {"mirror_pledge": object()})),
                 "mirrored report": (Authority, type("B", (Broker,), {"mirror_report": object()}))}
        for name, (authority, broker) in cases.items():
            with self.subTest(case=name), self.assertRaises(ValueError):
                LateAuditChallenge(Epoch(), authority(), broker(database))


if __name__ == "__main__":
    unittest.main(verbosity=1)
