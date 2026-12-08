"""Plan 81, step 3: the miner's ticket on an issuer-free chain (planned_work).

1. The node's own identity gets its own reservation as the assigned ticket, round 0,
   resolved by Core (pgnpreviewticketlane with assigned_ticket at the exact head).
2. The ticket's hour is the one signed in the reservation.
3. No early audit pledge at ticket time: the audit opens on the beacon after the claim.
4. Nobody else is served, and a moved plan anchor is refused.
4b. Audit I7: the request must be signed by the node's own miner. A peer that only names the node's
   script, or signs another head, anchor or round, starts no hour: nothing is reserved.
5. An old genesis never reaches this branch.
6. The status names the node as its own ready Work issuer, and its reports carry no early pledge.
"""
from pathlib import Path
import sys
import time
import unittest
from unittest import mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
import planned_work_gateway  # noqa: E402
from gold_chain_rules import SELF_RESERVATION_RULES, rules_for  # noqa: E402
from light_gateway import CoreObservationError, HeadChanged, InvalidScope  # noqa: E402
from planned_work_gateway import PlannedWorkGateway  # noqa: E402
from ticket_intent import early_ticket_challenge  # noqa: E402

CHAIN = "a1" * 32
OLD = "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"
HEAD = "c3" * 32
ANCHOR = "d4" * 32
ME = "0014" + "11" * 20
OTHER = "0014" + "22" * 20


class Piece:
    range = 123

    def __init__(self):
        # Read when the piece is made: a class-level time went stale when many test modules ran together.
        self.deadline = int(time.time()) + 1800

    def lease_wire(self):
        return "ab" * 40


class Service:
    def __init__(self):
        self.reserved = 0

    def window(self):
        return HEAD, ANCHOR, (123, 124)

    def reserve(self, now=None):
        self.reserved += 1
        return Piece()


SIGNED = "c2lnbmVk"  # what the node's miner signs in these tests
FORGED = "Zm9yZ2Vk"


class Signer:
    script = ME

    def __init__(self):
        self.verified = []

    def verify(self, actor, signature, challenge):
        self.verified.append((actor, signature, challenge))
        return signature == SIGNED and challenge == early_ticket_challenge(CHAIN, ANCHOR, 0, HEAD, ME)


class Assignments:
    def __init__(self):
        self.signer = Signer()

    def self_signer(self, genesis):
        return self.signer


def gateway(genesis=CHAIN):
    g = object.__new__(PlannedWorkGateway)
    g.genesis, g.archive_free_gold, g.atomic_reads = genesis, True, True
    g.initial_plan, g.publication_quotes = None, False
    g.early_audit_challenges = mock.Mock()
    g.ticket_assignments = Assignments()
    g.self_reservations = Service()
    g.gold_audit_centiles_at = lambda head: 4
    g._ready_head = lambda expected, operation: {"genesis": genesis, "head_hash": HEAD, "head_height": 9, "ready": True}
    g.calls = []

    def call(method, params):
        g.calls.append((method, params))
        return {"verified_head": HEAD, "verified_height": 9, "genesis": genesis, "anchor": ANCHOR,
                "request_id": "e5" * 32, "ticket_id": "f6" * 32, "range": "123", "start": "10", "end": "20"}
    g._call = call
    return g


def payload(actor=ME, anchor=ANCHOR, round_index=0, authorization=SIGNED):
    return {"anchor": anchor, "actor_script": actor, "round": round_index, "head_hash": HEAD,
            "engine_contract": True, "ticket_authorization": authorization}


class SelfTicketPlannedWorkTest(unittest.TestCase):
    def setUp(self):
        patcher = mock.patch.object(planned_work_gateway, "rules_for",
                                    lambda genesis: SELF_RESERVATION_RULES if genesis == CHAIN else rules_for(genesis))
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_own_ticket_is_the_reservation(self):
        g = gateway()
        work = g.planned_work(payload())["work"]
        self.assertEqual(work["assigned_ticket"], "ab" * 40)
        self.assertEqual(work["issued_round"], 0)
        self.assertEqual(work["range"], "123")
        self.assertTrue(1700 <= work["ticket_hour_left"] <= 1800)
        method, args = g.calls[0]
        self.assertEqual(method, "pgnpreviewticketlane")
        self.assertEqual((args[0], args[2], args[3], args[10], args[13]), (ANCHOR, ME, 0, HEAD, "ab" * 40))
        self.assertNotIn("early_audit", work)
        g.early_audit_challenges.offer.assert_not_called()

    def test_nobody_else_and_no_moved_plan(self):
        with self.assertRaises(InvalidScope):
            gateway().planned_work(payload(actor=OTHER))
        with self.assertRaises(InvalidScope):
            gateway().planned_work(payload(round_index=1))
        with self.assertRaises(HeadChanged):
            gateway().planned_work(payload(anchor="e7" * 32))

    def test_own_ticket_checks_the_miner_signature(self):
        g = gateway()
        g.planned_work(payload())
        self.assertEqual(g.ticket_assignments.signer.verified,
                         [(ME, SIGNED, early_ticket_challenge(CHAIN, ANCHOR, 0, HEAD, ME))])

    def test_a_peer_cannot_start_the_hour(self):
        # I7: the node's script with a signature that is not the miner's reserves nothing.
        for authorization in (FORGED, "", "not base64!", "c2lnbmVk=", "A" * 2052, 7, None):
            g = gateway()
            with self.assertRaises(InvalidScope, msg=repr(authorization)):
                g.planned_work(payload(authorization=authorization))
            self.assertEqual(g.self_reservations.reserved, 0)
            self.assertEqual(g.calls, [])

    def test_a_signature_for_another_head_starts_nothing(self):
        # A captured authorization is bound to its head: replayed at the next head, it is refused.
        g = gateway()
        g.ticket_assignments.signer.verify = lambda actor, signature, challenge: (
            challenge == early_ticket_challenge(CHAIN, ANCHOR, 0, "99" * 32, ME))
        with self.assertRaises(InvalidScope):
            g.planned_work(payload())
        self.assertEqual(g.self_reservations.reserved, 0)

    def test_core_unable_to_verify_reserves_nothing(self):
        g = gateway()

        def busy(actor, signature, challenge):
            raise CoreObservationError("Core could not verify the early audit signature")
        g.ticket_assignments.signer.verify = busy
        with self.assertRaises(CoreObservationError):
            g.planned_work(payload())
        self.assertEqual(g.self_reservations.reserved, 0)

    def test_old_genesis_never_self_reserves(self):
        g = gateway(OLD)
        g.ticket_assignments = None  # an issuer chain without an issuer: the self branch must not run
        g.early_audit_challenges = None
        with self.assertRaises(InvalidScope):  # ticket_authorization needs the issuer's early audits there
            g.planned_work(payload())
        self.assertEqual(g.self_reservations.reserved, 0)


class SelfIssuerStatusTest(unittest.TestCase):
    """6. The node's own light miner reads its gateway as ready: the node is its own Work issuer.

    The owned-Work client keeps a gateway whose work_issuer_ready is not True on hold ("ready": false),
    so without this the light miner of an issuer-free chain waits forever (banc 7, 8 Dec).
    """

    def status(self, genesis, assignments):
        from gold_gateway_server import GoldGateway
        g = object.__new__(GoldGateway)
        g.genesis, g.ticket_assignments, g.self_reservations = genesis, assignments, Service()
        g.work_signer = Signer()
        g.gold_plan_at = lambda head: ({"anchor": ANCHOR}, mock.Mock(actors=(OTHER,)))
        g.gold_lease_epoch_at = lambda head: None
        base = {"schema": "PGN_LIGHT_STATUS_V1", "genesis": genesis, "head_hash": HEAD, "head_height": 9, "ready": True}
        with mock.patch.object(PlannedWorkGateway, "status", lambda self: dict(base)):
            return g.status()

    def test_issuer_free_node_is_its_own_issuer(self):
        packet = self.status(CHAIN, Assignments())
        self.assertIs(packet["work_issuer_ready"], True)
        self.assertEqual(packet["work_issuer"], ME)
        self.assertNotIn("work_epoch", packet)

    def test_no_early_pledge_on_an_issuer_free_chain(self):
        # The early broker stays on for ticket authorizations, but reports there carry no early_ack:
        # staging, relayed reports and batches then follow the open audit path (banc 7, HTTP 400 before).
        free, old = gateway(), gateway(OLD)
        with mock.patch.object(planned_work_gateway, "rules_for",
                               lambda genesis: SELF_RESERVATION_RULES if genesis == CHAIN else rules_for(genesis)):
            self.check_pledges(free, old)

    def check_pledges(self, free, old):
        from compact_gold_batches import _early_pledges
        from relay_reports import early_pledges
        self.assertFalse(free.early_pledges)
        self.assertTrue(old.early_pledges)
        self.assertEqual((early_pledges(free), _early_pledges(free)), (False, False))
        self.assertEqual((early_pledges(old), _early_pledges(old)), (True, True))

    def test_issuer_chain_keeps_its_rule(self):
        none = mock.Mock(self_signer=lambda genesis: None)
        self.assertIs(self.status(OLD, none)["work_issuer_ready"], False)  # ME is not among the plan actors


if __name__ == "__main__":
    unittest.main()
