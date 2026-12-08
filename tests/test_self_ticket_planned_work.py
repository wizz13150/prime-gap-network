"""Plan 81, step 3: the miner's ticket on an issuer-free chain (planned_work).

1. The node's own identity gets its own reservation as the assigned ticket, round 0,
   resolved by Core (pgnpreviewticketlane with assigned_ticket at the exact head).
2. The ticket's hour is the one signed in the reservation.
3. No early audit pledge at ticket time: the audit opens on the beacon after the claim.
4. Nobody else is served, and a moved plan anchor is refused.
5. An old genesis never reaches this branch.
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
from light_gateway import HeadChanged, InvalidScope  # noqa: E402
from planned_work_gateway import PlannedWorkGateway  # noqa: E402

CHAIN = "a1" * 32
OLD = "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"
HEAD = "c3" * 32
ANCHOR = "d4" * 32
ME = "0014" + "11" * 20
OTHER = "0014" + "22" * 20


class Piece:
    deadline = int(time.time()) + 1800
    range = 123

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


class Signer:
    script = ME


class Assignments:
    def self_signer(self, genesis):
        return Signer()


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


def payload(actor=ME, anchor=ANCHOR, round_index=0):
    return {"anchor": anchor, "actor_script": actor, "round": round_index, "head_hash": HEAD,
            "engine_contract": True, "ticket_authorization": "c2lnbmVk"}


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

    def test_old_genesis_never_self_reserves(self):
        g = gateway(OLD)
        g.ticket_assignments = None  # an issuer chain without an issuer: the self branch must not run
        g.early_audit_challenges = None
        with self.assertRaises(InvalidScope):  # ticket_authorization needs the issuer's early audits there
            g.planned_work(payload())
        self.assertEqual(g.self_reservations.reserved, 0)


if __name__ == "__main__":
    unittest.main()
