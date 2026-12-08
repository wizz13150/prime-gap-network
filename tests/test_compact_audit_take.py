"""The relay's audit scheduler (CompactAuditRelay.take) applies one set of rules.

A take can come paired (current miners) or unpaired (miners that predate paired batches, or a relay
that does not advertise them). Both are answered by the same rules: who may audit what does not
depend on how the request is phrased.

Each test runs on a temporary SQLite database with a fake Core and a fake settlement.
Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_compact_audit_take.py
"""
import os
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

import compact_audit_relay  # noqa: E402
from compact_audit_relay import AUDIT_LEASE_SECONDS, CompactAuditRelay  # noqa: E402
from early_gold_challenges import ChallengeStore  # noqa: E402

GENESIS, TIP = "7" * 64, "a" * 64
REQUEST, REPORT, SEED, ANCHOR = "c" * 64, "d" * 64, "e" * 64, "f" * 64
OWNER, AUDITOR, OTHER = "0014" + "2" * 40, "0014" + "3" * 40, "0014" + "4" * 40
WORKER, SECOND_WORKER = "9" * 64, "8" * 64
SIGNATURE = "c2lnbmF0dXJl"  # Any canonical base64: the fake Core accepts every signature.
SALTS = ["1" * 64, "2" * 64, "3" * 64, "4" * 64, "5" * 64]
START = 1_800_000_000
HEIGHT = 10


def roster(*scripts):
    """A Gold ticket plan: 16 header bytes, then the actor scripts."""
    body = bytes(16) + bytes((len(scripts),))
    for script in scripts:
        raw = bytes.fromhex(script)
        body += bytes((len(raw),)) + raw
    return body.hex()


class RelayTest(unittest.TestCase):
    """A relay with one report of OWNER, whose ticket plan holds the three actors."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.database = str(Path(folder.name) / "relay.sqlite")
        self.now = START
        clock = mock.patch.object(compact_audit_relay, "time", lambda: self.now)
        clock.start()
        self.addCleanup(clock.stop)
        self.head = {"genesis": GENESIS, "head_hash": TIP, "head_height": 90, "ready": True}
        self.plan_actors = [OWNER, AUDITOR, OTHER]  # getpgngoldticketplan(tip)
        self.native_actors = [OWNER, OTHER]  # getpgngoldticketplan(tip, anchor), the early-audit roster
        self.self_rechecks = True
        self.distinct_operators = 1
        self.gateway = SimpleNamespace(
            genesis=GENESIS, _call=self.core, _ready_head=lambda *ignored: self.head,
            early_audit_challenges=object(), ticket_assignments=None, planned_work=self.planned_work)
        batches = SimpleNamespace(inclusion=self.inclusion, early_audit_assignment=self.early_inclusion)
        ChallengeStore(self.database)
        with compact_audit_relay.closing(compact_audit_relay.sqlite3.connect(self.database)) as db, db:
            db.execute("""INSERT INTO challenges (chain,request,head,owner,challenger,nonce,report,pledge,audit_deadline)
                VALUES (?,?,?,?,?,?,?,?,?)""", (GENESIS, REQUEST, SEED, OWNER, OTHER, "b" * 64, REPORT, "p",
                                                START + 2 * AUDIT_LEASE_SECONDS))
        self.relay = CompactAuditRelay(self.gateway, SimpleNamespace(batches=batches), self.database)

    # Fake Core and settlement.

    def core(self, method, arguments=None):
        if method == "decodescript":
            return {"address": "address-" + arguments[0]}
        if method == "verifymessage":
            return True
        if method == "getpgngoldticketplan" and arguments == [TIP]:
            return {"head_hash": TIP, "anchor": ANCHOR, "plan": roster(*self.plan_actors)}
        if method == "getpgngoldticketplan" and arguments == [TIP, ANCHOR]:
            return {"head_hash": TIP, "anchor": ANCHOR, "challenge_anchor": ANCHOR,
                    "plan": roster(*self.native_actors), "open_early_audit_answers": False}
        if method == "getpgnnetworkmetrics":
            return {"genesis": GENESIS, "bestblockhash": TIP, "audit_operator_policy": {
                "schema": "PGN_AUDIT_OPERATOR_POLICY_V1", "genesis": GENESIS, "activation_height": 0,
                "self_rechecks_permitted": self.self_rechecks,
                "required_distinct_other_operators": self.distinct_operators}}
        raise AssertionError(f"Unexpected Core call {method} {arguments}")

    def inclusion(self, request):
        self.assertEqual(request, {"head_hash": TIP, "request_id": REQUEST})
        return {"inclusion": {"block": REPORT, "seed": {"block": SEED}, "settlement": None, "owner": OWNER,
                              "height": HEIGHT, "anchor": ANCHOR, "round": 1, "audit_centiles": 5}}

    def early_inclusion(self, head, job):
        return {"owner": OWNER, "height": HEIGHT, "work": {
            "anchor": ANCHOR, "request_id": REQUEST, "start": "100", "end": "200", "assigned_ticket": True}}

    def planned_work(self, request, *, accepted_report):
        return {"work": {"request_id": REQUEST, "start": "100", "end": "200"}}

    # Requests.

    @staticmethod
    def job(slot, auditor=AUDITOR, *, early=False, open_slot=False, reassign=False):
        job = {"request_id": REQUEST, "report_block": REPORT, "seed_block": SEED, "slot": slot,
               "auditor": OWNER if open_slot else auditor, "salts": [] if early else SALTS,
               "start": "100", "end": "200"}
        if early:
            job["early"] = True
        if open_slot:
            job["open"] = True
        if open_slot or reassign:
            job["reassign"] = True
        return job

    def offer(self, job):
        return self.relay.offer({"head_hash": TIP, "job": job, "signature": SIGNATURE})

    def take(self, actor, *, limit=1, worker=WORKER, paired=False, local=()):
        payload = {"head_hash": TIP, "actor": actor, "signature": SIGNATURE, "limit": limit,
                   "local": list(local), "worker": worker}
        if paired:
            payload["paired"] = True
        return self.relay.take(payload)

    @staticmethod
    def retained(slot, *, early=False):
        return {"request_id": REQUEST, "slot": slot, "report_block": REPORT, "seed_block": SEED,
                "start": "100", "end": "200", "early": early}

    @staticmethod
    def granted(answer):
        return sorted((item["job"]["slot"], item["auditor"]) for item in answer["assignments"])


class OneRuleSet(RelayTest):
    """Paired and unpaired takes give the same answer to the same request."""

    def test_early_audit_outside_the_native_roster_is_refused_unpaired(self):
        # AUDITOR holds a ticket in the plan, but is not on the early audit roster of this anchor.
        self.offer(self.job(0, early=True, open_slot=True))
        self.assertEqual(self.take(AUDITOR)["assignments"], [])

    def test_early_audit_outside_the_native_roster_is_refused_paired(self):
        self.offer(self.job(0, early=True, open_slot=True))
        self.assertEqual(self.take(AUDITOR, paired=True)["assignments"], [])

    def test_early_audit_on_the_native_roster_is_granted_both_ways(self):
        for paired in (False, True):
            with self.subTest(paired=paired):
                self.setUp()
                self.offer(self.job(0, early=True, open_slot=True))
                self.assertEqual(self.granted(self.take(OTHER, paired=paired)), [(0, OTHER)])

    def test_repeated_auditor_permission_applies_both_ways(self):
        # With no distinct operator required, one auditor may hold both early slots of a report.
        for distinct, expected in ((1, [(0, OTHER)]), (0, [(0, OTHER), (1, OTHER)])):
            for paired in (False, True):
                with self.subTest(distinct=distinct, paired=paired):
                    self.setUp()
                    self.distinct_operators = distinct
                    self.offer(self.job(0, early=True, open_slot=True))
                    self.offer(self.job(1, early=True, open_slot=True))
                    self.assertEqual(self.granted(self.take(OTHER, limit=2, paired=paired)), expected)


class Scheduler(RelayTest):
    """Leases, worker binding, redraws and the local reservation."""

    def test_named_auditor_leases_bind_to_the_first_worker(self):
        offered = self.offer(self.job(0))
        self.assertEqual((offered["auditor"], offered["expires_at"]), (AUDITOR, START + AUDIT_LEASE_SECONDS))
        first = self.take(AUDITOR, paired=True)
        self.assertEqual(first["worker"], WORKER)
        self.assertIs(first["paired_batch"], True)
        [assignment] = first["assignments"]
        self.assertEqual((assignment["id"], assignment["expires_at"]), (offered["id"], START + AUDIT_LEASE_SECONDS))
        # The same worker asking again, later, gets the same lease and the same deadline.
        self.now += 600
        [again] = self.take(AUDITOR, paired=True)["assignments"]
        self.assertEqual((again["lease"], again["expires_at"]), (assignment["lease"], assignment["expires_at"]))
        # Another worker of the same actor, or an unscoped lookup, gets nothing while the lease runs.
        self.assertEqual(self.take(AUDITOR, worker=SECOND_WORKER, paired=True)["assignments"], [])
        unscoped = self.relay.take({"head_hash": TIP, "actor": AUDITOR, "signature": SIGNATURE})
        self.assertIsNone(unscoped["assignment"])

    def test_other_actors_cannot_take_a_running_lease(self):
        self.offer(self.job(0, reassign=True))
        self.assertEqual(self.take(OTHER)["assignments"], [])
        self.now += AUDIT_LEASE_SECONDS - 1
        self.assertEqual(self.take(OTHER)["assignments"], [])

    def test_expired_reassignable_lease_is_redrawn_for_another_actor(self):
        self.offer(self.job(0, reassign=True))
        [held] = self.take(AUDITOR)["assignments"]
        self.now += AUDIT_LEASE_SECONDS
        [redrawn] = self.take(OTHER)["assignments"]
        self.assertEqual(redrawn["auditor"], OTHER)
        self.assertNotEqual(redrawn["lease"], held["lease"])
        self.assertEqual(redrawn["expires_at"], self.now + AUDIT_LEASE_SECONDS)
        # The previous holder no longer gets the slot back.
        self.assertEqual(self.take(AUDITOR)["assignments"], [])

    def test_redraw_needs_a_ticket_in_the_plan(self):
        self.offer(self.job(0, reassign=True))
        self.take(AUDITOR)
        self.now += AUDIT_LEASE_SECONDS
        self.plan_actors = [OWNER, AUDITOR]
        self.assertEqual(self.take(OTHER)["assignments"], [])

    def test_lease_without_reassignment_stays_with_its_auditor(self):
        self.offer(self.job(0))
        [held] = self.take(AUDITOR)["assignments"]
        self.now += AUDIT_LEASE_SECONDS
        self.assertEqual(self.take(OTHER)["assignments"], [])
        [renewed] = self.take(AUDITOR)["assignments"]
        self.assertEqual(renewed["auditor"], AUDITOR)
        self.assertNotEqual(renewed["lease"], held["lease"])

    def test_paired_owner_recheck_grants_both_slots_of_one_report(self):
        self.offer(self.job(0, early=True, open_slot=True))
        self.offer(self.job(1, early=True, open_slot=True))
        answer = self.take(OWNER, limit=2, paired=True)
        self.assertIs(answer["paired_batch"], True)
        self.assertEqual(self.granted(answer), [(0, OWNER), (1, OWNER)])
        self.assertEqual(len({item["lease"] for item in answer["assignments"]}), 2)

    def test_owner_recheck_needs_the_operator_policy(self):
        self.self_rechecks = False
        self.offer(self.job(0, early=True, open_slot=True))
        self.offer(self.job(1, early=True, open_slot=True))
        self.assertEqual(self.take(OWNER, limit=2, paired=True)["assignments"], [])

    def test_local_reservation_excludes_remote_grants(self):
        answer = self.take(OWNER, local=[self.retained(0)])
        self.assertEqual(answer["local"], [[REQUEST, 0, START + AUDIT_LEASE_SECONDS]])
        # An open slot of the reserved report goes to nobody else.
        self.offer(self.job(1, open_slot=True))
        self.assertEqual(self.take(OTHER)["assignments"], [])
        # Neither does a slot offered to a named auditor: the offer starts no lease.
        named = self.offer(self.job(1, auditor=AUDITOR))
        self.assertIsNone(named["expires_at"])
        self.assertEqual(self.take(AUDITOR)["assignments"], [])

    def test_running_remote_lease_excludes_a_local_reservation(self):
        self.offer(self.job(1))
        self.take(AUDITOR)
        answer = self.take(OWNER, local=[self.retained(0)])
        self.assertEqual((answer["assignments"], answer["local"]), ([], []))

    def test_local_retry_returns_the_same_deadline(self):
        first = self.take(OWNER, local=[self.retained(0)])
        self.now += 600
        again = self.take(OWNER, local=[self.retained(0)])
        self.assertEqual(again["local"], first["local"])
        # Another worker of the owner cannot take the reserved report.
        other = self.take(OWNER, worker=SECOND_WORKER, local=[self.retained(0)])
        self.assertEqual(other["local"], [])


if __name__ == "__main__":
    unittest.main(verbosity=1)
