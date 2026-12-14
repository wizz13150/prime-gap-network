"""A ticket that holds several Golds loses none of them when its audit hour runs out.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_gold_survives_expiry.py
"""
from contextlib import closing
import json
import os
from pathlib import Path
import sqlite3
from struct import pack
import sys
import tempfile
from time import time
from types import SimpleNamespace
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]
for extra in os.environ.get("PGN_GOLD_EXTRA", "").split(os.pathsep):
    if extra:
        sys.path.append(extra)

import light_ticket_cycle as cycle  # noqa: E402
import light_work_client as client  # noqa: E402
from compact_audit_relay import CompactAuditRelay  # noqa: E402
from early_gold_challenges import ChallengeStore  # noqa: E402
from light_gateway import CoreObservationError, InvalidScope  # noqa: E402
from open_ticket_assignments import OpenTicketAssignments  # noqa: E402
from planned_gold_settlement import PlannedGoldSettlement  # noqa: E402

GENESIS = client.PRIVATE_FRESH_GOLD_GENESIS
TIP, BLOCK, REQUEST = "a" * 64, "b" * 64, "c" * 64
REPORT, SEED = "d" * 64, "e" * 64
ISSUER, OWNER = "0014" + "1" * 40, "0014" + "2" * 40
ORDINAL, HOUR, START = 77, 3600, 1_800_000_000
PROOF = (b"\0" * 60 + pack("<Q", ORDINAL)).hex()


class IssuerTest(unittest.TestCase):
    """One report of which one audit is done, an hour after it was delivered."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.database = Path(folder.name) / "publications.sqlite"
        self.now = START
        self.published = None
        self.gateway = SimpleNamespace(
            genesis=GENESIS, archive_free_gold=True, _call=self.core, _ready_head=lambda *args: self.head,
            gold_lease_epoch_at=lambda head: SimpleNamespace(locator=lambda issuer, ordinal: (1, ordinal // 2)))
        self.head = {"genesis": GENESIS, "head_hash": TIP, "head_height": 90, "ready": True}
        self.tickets = OpenTicketAssignments(self.database, SimpleNamespace(script=ISSUER), clock=lambda: self.now)
        self.gateway.gold_settlement = PlannedGoldSettlement(self.gateway, self.database)
        ChallengeStore(self.database)
        CompactAuditRelay(self.gateway, self.gateway.gold_settlement, self.database)
        self.write("""INSERT INTO work_epoch_leases (epoch,owner,client_round,ordinal,proof,genesis,anchor,issuer,
            request_id,expires,submitted,issued_time) VALUES ('epoch',?,1,?,?,?,?,?,?,?,1,?)""",
                   OWNER, pack("<Q", ORDINAL), PROOF, GENESIS, GENESIS, ISSUER, REQUEST, START + 24 * HOUR, START)
        self.write("""INSERT INTO challenges (chain,request,head,owner,challenger,nonce,report,pledge,audit_deadline)
            VALUES (?,?,?,?,?,?,?,?,?)""", GENESIS, REQUEST, SEED, OWNER, ISSUER, "f" * 64, REPORT, "p", START + HOUR)
        self.write("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                   GENESIS, REQUEST, GENESIS, "00", 1, OWNER, "0" * 64, "0" * 64, TIP, "s")
        self.write("INSERT INTO compact_gold_assignments VALUES (?,?,?)", GENESIS, REQUEST, PROOF)
        for slot, answer in enumerate(("answer", None)):
            job = json.dumps({"report_block": REPORT, "seed_block": SEED, "slot": slot}).encode()
            self.write("INSERT INTO compact_gold_audit_slots VALUES (?,?,?,?,?,?,?)",
                       GENESIS, f"slot{slot}", REQUEST, OWNER, job, "s", answer)
        self.give_audit()

    def write(self, sql, *values):
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute(sql, values)

    def read(self, sql):
        with closing(sqlite3.connect(self.database)) as db:
            return db.execute(sql).fetchone()[0]

    def give_audit(self):
        self.write("INSERT INTO compact_gold_audit_leases VALUES (?,?,?,?,?,?)",
                   GENESIS, "slot1", "auditor", "lease", self.now + HOUR, 1)

    def record_block(self, block):
        self.write("INSERT INTO compact_gold_batches VALUES (?,?,?,?,?,?)",
                   GENESIS, TIP, REQUEST, "root", block, 80 if block else None)
        self.write("INSERT INTO compact_gold_batch_members VALUES (?,?,?,?,?,?,?)",
                   GENESIS, TIP, REQUEST, REQUEST, 0, "[]", "s")

    def core(self, method, arguments=None):
        if method == "getpgnauditstate":
            return []
        if method == "getblockhash":
            return BLOCK
        if method == "getblockheader":
            return {"confirmations": 3}
        self.assertEqual((method, arguments["lease_ordinal"], arguments["actor"], arguments["round"],
                          arguments["expected_head"]), ("pgnpreviewticketlane", ORDINAL, ISSUER, ORDINAL // 2, TIP))
        if self.published is None:
            raise CoreObservationError("Core read pgnpreviewticketlane failed")
        return {"request_id": REQUEST, **({"published_gold_block": BLOCK} if self.published else {})}

    def expire(self):
        return self.tickets.expire_audits(self.gateway, self.head, GENESIS)

    def test_nothing_moves_before_the_hour(self):
        self.now += HOUR - 1
        self.assertEqual(self.expire(), [])
        self.assertEqual(self.read("SELECT count(*) FROM compact_gold_audit_leases"), 1)

    def test_ticket_with_a_block_keeps_its_other_golds(self):
        self.record_block(BLOCK)
        for _ in range(24):
            self.now += HOUR
            self.assertEqual(self.expire(), [])
            self.assertEqual(self.read("SELECT count(*) FROM compact_gold_reports"), 1, "the other Golds are lost")
            self.assertEqual(self.read("SELECT count(*) FROM compact_gold_audit_slots WHERE answer='answer'"), 1)
            self.assertEqual(self.read("SELECT count(*) FROM compact_gold_audit_leases"), 0,
                             "the silent auditor still holds the missing audit")
            # The ticket's hour never moves (Alex, 7 December 2026): only its auditors get a new hour.
            self.assertEqual(self.read("SELECT audit_deadline FROM challenges"), START + HOUR, "the ticket's hour moved")
            self.assertEqual(self.read("SELECT audit_relaunch FROM challenges"), self.now)
            self.give_audit()
        # A day after its hour without its miner's final receipt, the ticket is closed (FV, 7 December 2026):
        # its auditors are no longer relaunched, its hour stays, and none of its Golds is deleted.
        last = self.now
        for _ in range(48):
            self.now += HOUR
            self.assertEqual(self.expire(), [])
            self.assertEqual(self.read("SELECT count(*) FROM compact_gold_reports"), 1, "the other Golds are lost")
            self.assertEqual(self.read("SELECT audit_deadline FROM challenges"), START + HOUR, "the ticket's hour moved")
            self.assertEqual(self.read("SELECT audit_relaunch FROM challenges"), last, "a closed ticket was relaunched")
        self.assertEqual(self.read("SELECT count(*) FROM expired_gold_reports"), 0)

    def test_block_this_node_did_not_record(self):
        self.record_block(None)
        self.published = True
        self.now += HOUR
        self.assertEqual(self.expire(), [], "the issuer stopped right after publishing, and the other Golds are lost")
        self.assertEqual(self.read("SELECT count(*) FROM compact_gold_reports"), 1)

    def test_ticket_without_a_block_changes_miner(self):
        for published in (False, None):
            with self.subTest(core_answers=published is not None):
                self.setUp()
                self.record_block(None)
                self.published = published
                self.now += HOUR
                self.assertEqual(self.expire(), [REQUEST])
                self.assertEqual(self.read("SELECT submitted FROM work_epoch_leases"), 0)
                self.assertEqual(self.read("SELECT count(*) FROM expired_gold_reports"), 1)
                # A Gold the first miner was about to publish is refused from now on.
                with self.assertRaises(InvalidScope):
                    self.gateway.gold_settlement.batches.require((GENESIS, TIP, REQUEST), "root")


class MinerTest(unittest.TestCase):
    """The miner holds Golds of several tickets; the hour of one of them ran out."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.pending = self.root / "gold-pending-publication.json"
        (self.root / "gold-followups").mkdir()
        (self.root / "tickets" / REQUEST).mkdir(parents=True)
        self.refusal = {}
        self.settled = {}
        self.miner = object.__new__(cycle.LightTicketCycle)
        self.miner.outbox = SimpleNamespace(root=self.root)
        self.miner.script, self.miner.sign = OWNER, lambda challenge: "signature"
        self.miner._ready_head = lambda: TIP
        self.miner._retained_report = lambda ticket, root=None: (None, None)
        self.submitted = []
        self.miner.client = SimpleNamespace(
            genesis=GENESIS, gold_followup_head=TIP, settled_compact_report=self.settled_report,
            planned_gold_work=self.gold_work, submit_planned_gold=self.submit)
        for name, replacement in (("verify_report_reveal", lambda sealed, root: sealed["body"]),
                                  ("sign_publication", lambda *args, **options: "proof")):
            patched = mock.patch.object(cycle, name, replacement)
            patched.start()
            self.addCleanup(patched.stop)

    def body(self, request):
        return {"genesis": GENESIS, "request_id": request, "ticket": request, "target_numerator": "55",
                "target_denominator": "2", "computed": {"best": [{"lower_prime": "150069200667692740981", "gap": 1366}]}}

    def keep_golds_of(self, request):
        root = "7" * 64
        intent = {"schema": "PGN_GOLD_FOLLOWUP_INTENT_V1", "genesis": GENESIS, "owner": OWNER, "request": request,
                  "ticket": request, "target": {"numerator": "55", "denominator": "2"}, "retained_manifest": None,
                  "commitment": root, "membership_root": None, "rosette_root": root,
                  "sealed": {"report_root": root, "body": self.body(request)}}
        (self.root / "gold-followups" / f"{request}.json").write_bytes(json.dumps(intent).encode())
        self.settled[request] = {"details_root": root}

    def settled_report(self, parent, request, owner):
        found = self.settled[request]
        if isinstance(found, Exception):
            raise found
        return found

    def gold_work(self, parent, request, **scope):
        if request in self.refusal:
            raise self.refusal[request]
        return {"work": {"target_numerator": "55", "target_denominator": "2", "height": 91}}

    def submit(self, parent, request, *rest, **options):
        if request in self.refusal:
            raise self.refusal[request]
        self.submitted.append(request)
        return {"accepted": True, "request_id": request, "height": 91, "block": BLOCK}

    def publish(self):
        return self.miner.publish_audited_gold_followup(None)

    def next_block_for_rotation(self, height):
        head = f"{height:064x}"
        self.miner._ready_head = lambda: head
        self.miner.client.gold_followup_head = head

    def test_long_gold_catalogue_cannot_monopolize_other_tickets(self):
        requests = ["1" * 64, "5" * 64, "9" * 64]
        def body(request):
            report = MinerTest.body(self, request)
            report["computed"]["best"] = [dict(lower_prime=str(150069200667692740981 + i * 2000),
                                               gap=1366) for i in range(12)]
            return report
        self.body = body
        for request in reversed(requests):
            self.keep_golds_of(request)
        counts = dict.fromkeys(requests, 0)
        def work(parent, request, **scope):
            result = self.gold_work(parent, request, **scope)
            lower = int(scope["gold_candidate"]["lower_prime"])
            if lower < 150069200667692740981 + 2000 * counts[request]:
                result["work"]["claimed_gold_block"] = BLOCK
            return result
        self.miner.client.planned_gold_work = work
        for height in range(9):
            self.next_block_for_rotation(height + 1)
            self.assertTrue(self.publish()["accepted"])
            counts[self.submitted[-1]] += 1
        self.assertEqual(self.submitted, requests * 3)
        self.assertEqual(len(set(counts.values())), 1)

    def test_changed_head_during_paid_prefix_yields_turn_without_losing_catalogue(self):
        a,b,c = ["1" * 64, "5" * 64, "9" * 64]
        def body(request):
            report = MinerTest.body(self, request)
            report["computed"]["best"] = [dict(lower_prime=str(150069200667692740981 + i * 2000),
                                               gap=1366) for i in range(12)]
            return report
        self.body = body
        for request in [a,b,c]:
            self.keep_golds_of(request)
        counts = dict.fromkeys([a,b,c], 0)
        def work(parent, request, **scope):
            result = self.gold_work(parent, request, **scope)
            lower = int(scope["gold_candidate"]["lower_prime"])
            index = (lower - 150069200667692740981) // 2000
            if request == b and index == 6 and int(parent, 16) < 6:
                raise client.WorkHeadChanged("chain advanced while scanning B")
            if index < counts[request] or (request == b and index < 7):
                result["work"]["claimed_gold_block"] = BLOCK
            return result
        self.miner.client.planned_gold_work = work
        changes = []
        for height in range(1,7):
            self.next_block_for_rotation(height)
            try:
                self.assertTrue(self.publish()["accepted"])
            except client.WorkHeadChanged:
                changes.append(height)
            else:
                counts[self.submitted[-1]] += 1
        self.assertEqual(changes, [2,5])
        self.assertEqual(self.submitted, [a,c,a,c])
        self.next_block_for_rotation(7)
        self.assertTrue(self.publish()["accepted"])
        self.next_block_for_rotation(8)
        self.assertTrue(self.publish()["accepted"])
        self.assertEqual(self.submitted[-2:], [a,b])

    def test_removed_previous_ticket_does_not_skip_successor(self):
        a,b,c = ["1" * 64, "5" * 64, "9" * 64]
        for request in [a,b,c]:
            self.keep_golds_of(request)
        self.settled[a] = None
        self.assertTrue(self.publish()["accepted"])
        (self.root / "gold-followups" / (b + ".json")).unlink()
        self.keep_golds_of(a)
        self.next_block_for_rotation(2)
        self.assertTrue(self.publish()["accepted"])
        self.assertEqual(self.submitted, [b, c])

    def test_ticket_finished_by_another_miner(self):
        for request in ("1" * 64, "2" * 64):
            self.keep_golds_of(request)
        self.settled["1" * 64] = client.WorkConfirmedReportMismatch("Confirmed Gold report does not match")
        self.assertIsNotNone(self.publish(), "a ticket given to another miner holds all the other Golds")
        self.assertEqual(self.submitted, ["2" * 64])

    def stale_turn(self, when):
        a, b = "1" * 64, "5" * 64
        head = [TIP]
        seen = []
        self.miner._ready_head = lambda: head[0]
        self.miner.client.gold_followup_head = TIP
        for request in (a, b):
            self.keep_golds_of(request)
        def settled(parent, request, owner):
            seen.append(request)
            if parent != head[0]:
                raise client.WorkHeadChanged("obsolete lookup")
            return self.settled_report(parent, request, owner)
        def work(parent, request, **scope):
            result = self.gold_work(parent, request, **scope)
            if when == "claimed" and request == a:
                result["work"]["claimed_gold_block"] = BLOCK
                head[0] = BLOCK
            return result
        def sign(*args, **kwargs):
            if when == "sign" and head[0] == TIP:
                head[0] = BLOCK
            return "proof"
        def submit(parent, request, *rest, **options):
            if request == a and when in ("pending", "send"):
                if when == "pending" and head[0] == TIP:
                    raise client.WorkServiceUnavailable("reply lost")
                head[0] = BLOCK
                raise client.WorkHeadChanged("replaced")
            return self.submit(parent, request, *rest, **options)
        self.miner.client.settled_compact_report = settled
        self.miner.client.planned_gold_work = work
        self.miner.client.submit_planned_gold = submit
        with mock.patch.object(cycle, "sign_publication", sign):
            if when == "pending":
                self.assertIsNone(self.publish())
                self.assertTrue(self.pending.is_file())
                head[0] = BLOCK
            self.assertIsNone(self.publish())
            self.assertFalse(self.pending.exists())
            self.assertEqual(self.submitted, [])
            self.assertEqual(seen, [a, b] if when == "claimed" else [a])
            self.assertTrue((self.root / "gold-followups" / (a + ".json")).is_file())
            self.miner.client.gold_followup_head = BLOCK
            self.assertTrue(self.publish()["accepted"])
            self.assertEqual(self.submitted, [b])
            self.assertEqual(seen, [a, b, b] if when == "claimed" else [a, b])
            if when == "sign":
                self.assertTrue(self.publish()["accepted"])
                self.assertEqual(self.submitted, [b, a])

    def test_head_changed_when_signing_a(self):
        self.stale_turn("sign")

    def test_head_changed_when_submitting_a(self):
        self.stale_turn("send")

    def test_head_changed_when_recovering_a(self):
        self.stale_turn("pending")

    def test_head_changed_after_claimed_a(self):
        self.stale_turn("claimed")

    def test_one_ticket_in_trouble(self):
        for request in ("1" * 64, "2" * 64):
            self.keep_golds_of(request)
        for trouble in (client.WorkConnectionError("Work service returned HTTP 400"),
                        client.WorkServiceUnavailable("Work service returned HTTP 503")):
            with self.subTest(trouble=str(trouble)):
                self.submitted.clear()
                self.refusal["1" * 64] = trouble
                self.assertIsNotNone(self.publish())
                self.assertEqual(self.submitted, ["2" * 64])

    def test_trouble_is_still_reported(self):
        self.keep_golds_of("1" * 64)
        self.refusal["1" * 64] = client.WorkConnectionError("Work service returned HTTP 400")
        with self.assertRaises(client.WorkConnectionError):
            self.publish()

    def count_settled_lookups(self):
        calls = []
        original = self.settled_report

        def counted(parent, request, owner):
            calls.append((parent, request))
            return original(parent, request, owner)
        self.miner.client.settled_compact_report = counted
        return calls

    def move_head(self, head):
        self.miner._ready_head = lambda: head
        self.miner.client.gold_followup_head = head

    def test_quiet_follow_up_waits_for_the_next_block(self):
        self.keep_golds_of("1" * 64)
        self.settled["1" * 64] = None  # not settled yet: only a new block can change that
        calls = self.count_settled_lookups()
        for _ in range(5):
            self.assertIsNone(self.publish())
        self.assertEqual(len(calls), 1, "a follow-up with nothing to do is read again every second")
        self.move_head(BLOCK)
        self.assertIsNone(self.publish())
        self.assertEqual(calls[-1], (BLOCK, "1" * 64), "the next block looks at it again")

    def test_follow_up_in_error_is_reported_once_per_block(self):
        self.keep_golds_of("1" * 64)
        self.settled["1" * 64] = {"details_root": "9" * 64}  # another catalogue: a data error
        calls = self.count_settled_lookups()
        with self.assertRaises(ValueError):
            self.publish()
        self.assertIsNone(self.publish())
        self.assertEqual(len(calls), 1)
        self.move_head(BLOCK)
        with self.assertRaises(ValueError):
            self.publish()

    def test_network_trouble_is_tried_again_at_once(self):
        self.keep_golds_of("1" * 64)
        self.settled["1" * 64] = client.WorkConnectionError("Work service returned HTTP 400")
        calls = self.count_settled_lookups()
        for _ in range(2):
            with self.assertRaises(client.WorkConnectionError):
                self.publish()
        self.assertEqual(len(calls), 2, "a network trouble must not wait for the next block")

    def test_quiet_follow_up_does_not_hold_a_new_one(self):
        self.keep_golds_of("1" * 64)
        self.settled["1" * 64] = None
        self.assertIsNone(self.publish())
        self.keep_golds_of("2" * 64)
        self.assertIsNotNone(self.publish(), "a follow-up added on the same block is still published")
        self.assertEqual(self.submitted, ["2" * 64])

    def publication(self, parent):
        self.pending.write_bytes(json.dumps({
            "genesis": GENESIS, "actor": OWNER, "parent": parent, "request_id": REQUEST, "ticket": REQUEST,
            "report_root": "7" * 64, "commitment": "8" * 64, "proof": "proof", "height": 91, "claim": "claim",
            "audit_receipts": None, "sealed_report": {"body": self.body(REQUEST)}}).encode())

    def recover(self):
        return self.miner._recover_genesis_publication(self.pending)

    def test_expired_publication_frees_the_miner(self):
        self.publication(BLOCK)
        self.refusal[REQUEST] = client.WorkConnectionError("Work service returned HTTP 400")
        self.assertIsNone(self.recover(), "one refused Gold blocks every later report of this miner")
        self.assertFalse(self.pending.exists())

    def test_refusal_on_the_current_head_keeps_the_publication(self):
        self.publication(TIP)
        self.refusal[REQUEST] = client.WorkConnectionError("Work service returned HTTP 400")
        with self.assertRaises(client.WorkConnectionError):
            self.recover()
        self.assertTrue(self.pending.exists())

    def test_silent_issuer_has_an_hour(self):
        self.publication(BLOCK)
        self.refusal[REQUEST] = client.WorkServiceUnavailable("Work-service connection failed")
        with self.assertRaises(client.WorkServiceUnavailable):
            self.recover()
        self.assertTrue(self.pending.exists(), "the issuer may still hold the receipt")
        os.utime(self.pending, (time() - HOUR - 1,) * 2)
        self.assertIsNone(self.recover())
        self.assertFalse(self.pending.exists())

    def test_accepted_publication(self):
        self.publication(BLOCK)
        self.assertEqual(self.recover()["block"], BLOCK)
        self.assertFalse(self.pending.exists())


if __name__ == "__main__":
    unittest.main()
