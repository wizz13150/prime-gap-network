"""Plan 81, section 16: Work reports and compact audit offers carried by the neighbour relay.

1. Verdicts: True, False (forged or malformed, a strike), None (unknown head or
   block, checked again later) and STALE (older head, lease or hour over, no strike).
2. A valid piece travels A to B to C and reaches each node's store through the
   gateway route; a forged one stops at the first neighbour, which strikes its sender.
3. The audit kind runs the real CompactAuditRelay checks and store.
"""
from base64 import b64encode
from collections import deque
from contextlib import closing
from hashlib import sha256
import os
from pathlib import Path
import shutil
import sqlite3
import sys
import tempfile
from types import SimpleNamespace
import unittest

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
from compact_audit_dialogue import dialogue_challenge
from compact_audit_relay import CompactAuditRelay
from gold_audit_proof import GoldReport
from light_gateway import ActorOrRoundNotAssigned, CoreObservationError, HeadChanged, InvalidScope
from native_work_transport import ReplyRouter
from neighbour_relay import NeighbourRelay
from planned_gold_settlement import PlannedGoldSettlement
import relay_reports
from relay_reports import (AuditKind, ReportKind, decode_audit, decode_report, encode_audit, encode_report,
                           register_report_kinds)
from work_relay import STALE, is_relay_frame

GENESIS = "7f" * 32
HEAD = "a1" * 32
OLD_HEAD = "a0" * 32
UNKNOWN_HEAD = "ff" * 32
ANCHOR = "c3" * 32
REQUEST = "d4" * 32
REPORT_BLOCK = "e5" * 32
SEED_BLOCK = "e6" * 32
OWNER = "0014" + "22" * 20
AUDITOR = "0014" + "33" * 20
ROUND = 3
RANGE = 7


def sign(address, challenge):
    return b64encode(sha256((address + "|" + challenge).encode("ascii")).digest()).decode("ascii")


def address_of(script):
    return "addr" + script[-8:]


def report_payload(head=HEAD, **changes):
    payload = {"anchor": ANCHOR, "actor_script": OWNER, "round": ROUND, "head_hash": head,
               "count_root": "11" * 32, "scientific_root": "12" * 32}
    payload.update(changes)
    claim = GoldReport(GENESIS, REQUEST, RANGE, payload["round"], OWNER, payload["count_root"],
                       payload["scientific_root"], payload.get("assigned_ticket"))
    payload.setdefault("signature", sign(address_of(OWNER), claim.challenge(head)))
    return payload


def audit_job(**changes):
    job = {"request_id": REQUEST, "slot": 0, "auditor": AUDITOR, "salts": [f"{i + 1:02x}" * 32 for i in range(5)],
           "start": "100", "end": "200", "report_block": REPORT_BLOCK, "seed_block": SEED_BLOCK}
    job.update(changes)
    return job


def audit_signature(job, owner=OWNER):
    return sign(address_of(owner), dialogue_challenge(GENESIS, SEED_BLOCK, owner, "offer", job))


class Batches:
    def __init__(self, gateway):
        self.gateway = gateway

    def inclusion(self, query):
        if REPORT_BLOCK not in self.gateway.blocks:
            return {"inclusion": None}
        return {"inclusion": {"block": REPORT_BLOCK, "seed": {"block": SEED_BLOCK}, "owner": OWNER,
                              "settlement": None, "audit_centiles": 5, "height": 9}}

    def early_audit_assignment(self, head, job):
        if REPORT_BLOCK not in self.gateway.blocks:
            return None
        return {"block": REPORT_BLOCK, "seed": {"block": SEED_BLOCK}, "owner": OWNER, "height": 9,
                "work": {"anchor": ANCHOR}}


class Gateway:
    """The gateway surface the kinds use, with the real CompactAuditRelay behind compact_audit_offer."""

    genesis = GENESIS
    archive_free_gold = True
    early_audit_challenges = None
    ticket_assignments = None

    def __init__(self, folder, *, trust_all=False):
        self.trust_all = trust_all
        self.head, self.height = HEAD, 10
        self.blocks = {HEAD: 10, OLD_HEAD: 9, REPORT_BLOCK: 8, SEED_BLOCK: 8}
        self.staged = []
        self.database = os.path.join(folder, "gold.sqlite")
        self.gold_settlement = SimpleNamespace(database=self.database, batches=Batches(self))
        self.compact_audits = CompactAuditRelay(self, self.gold_settlement, self.database)

    # Core surface
    def _head(self):
        return {"genesis": GENESIS, "head_hash": self.head, "head_height": self.height, "ready": True}

    def _ready_head(self, expected, operation):
        head = self._head()
        if expected is not None and expected != head["head_hash"]:
            raise HeadChanged("Expected head is no longer current")
        return head

    def _call(self, method, args=None):
        if method == "getblockheader":
            if args[0] not in self.blocks:
                raise CoreObservationError("Core read getblockheader failed")
            return {"hash": args[0], "height": self.blocks[args[0]]}
        if method == "decodescript":
            return {"address": address_of(args[0])}
        if method == "verifymessage":
            address, signature, challenge = args
            return self.trust_all or signature == sign(address, challenge)
        raise AssertionError(method)

    # gateway routes
    def planned_work(self, scope):
        head = self._ready_head(scope["head_hash"], "planned work")
        if scope["round"] != ROUND:
            raise ActorOrRoundNotAssigned("Actor or round is absent from the anchored plan")
        return {**head, "work": {"request_id": REQUEST, "range": str(RANGE), "start": "100", "end": "200",
                                 "ticket_id": "f1" * 32}}

    def planned_report(self, payload):
        self.planned_work({key: payload[key] for key in ("anchor", "actor_script", "round", "head_hash")})
        if payload not in self.staged:
            self.staged.append(payload)
        return {"report_staged": True}

    def compact_audit_offer(self, payload):
        return self.compact_audits.offer(payload)

    def slots(self):
        with closing(sqlite3.connect(self.database)) as db:
            return db.execute("SELECT request_id,auditor,owner_signature FROM compact_gold_audit_slots").fetchall()


class Folder(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp(prefix="relay-reports-")
        self.addCleanup(shutil.rmtree, self.folder, True)

    def gateway(self, name="a", **options):
        path = os.path.join(self.folder, name)
        os.makedirs(path, exist_ok=True)
        return Gateway(path, **options)


class ReportVerdictTest(Folder):
    def setUp(self):
        super().setUp()
        self.g = self.gateway()
        self.kind = ReportKind(self.g)

    def test_encoding_is_canonical(self):
        piece = encode_report(GENESIS, report_payload())
        self.assertEqual(decode_report(piece), (GENESIS, report_payload()))
        with self.assertRaises(ValueError):
            decode_report(piece.replace(b'{"genesis"', b'{ "genesis"'))
        with self.assertRaises(ValueError):
            decode_report(b'{"genesis":"x","report":{},"more":1}')
        self.assertLess(len(piece), relay_reports.MAX_REPORT_BYTES)

    def test_valid_report(self):
        self.assertIs(self.kind.verify(encode_report(GENESIS, report_payload())), True)

    def test_forged_and_malformed_reports(self):
        cases = [
            encode_report(GENESIS, report_payload(signature=report_payload(count_root="13" * 32)["signature"])),
            encode_report(GENESIS, report_payload(count_root="13" * 32, signature=report_payload()["signature"])),
            encode_report("70" * 32, report_payload()),
            encode_report(GENESIS, report_payload(signature="not base64!")),
            encode_report(GENESIS, {**report_payload(), "extra": 1}),
            encode_report(GENESIS, report_payload(round=ROUND + 1)),  # not in the anchored plan
            b"not json",
        ]
        for piece in cases:
            self.assertIs(self.kind.verify(piece), False, piece[:80])

    def test_unknown_head_is_judged_later(self):
        self.assertIsNone(self.kind.verify(encode_report(GENESIS, report_payload(head=UNKNOWN_HEAD))))

    def test_report_on_an_older_head_is_stale(self):
        self.assertEqual(self.kind.verify(encode_report(GENESIS, report_payload(head=OLD_HEAD))), STALE)

    def test_expired_lease_is_stale(self):
        class Leases:
            def require_current(self, db, claim, *, early):
                raise InvalidScope("The ticket lease expired before the report was submitted")
        self.g.ticket_assignments = Leases()
        self.assertEqual(self.kind.verify(encode_report(GENESIS, report_payload())), STALE)

    def test_delivery_reaches_the_gateway_store_and_is_announced(self):
        kind = self.kind
        kind.deliver(encode_report(GENESIS, report_payload()))
        self.assertEqual(self.g.staged, [report_payload()])
        self.assertEqual(kind.pieces(), [encode_report(GENESIS, report_payload())])
        self.g.head, self.g.height = "a2" * 32, 11  # a new block: the miner signs again
        self.assertEqual(kind.pieces(), [])

    def test_gateway_route_is_watched_when_registered(self):
        relay = NeighbourRelay(Core(), ReplyRouter(Core()), lambda: None)
        reports, audits = register_report_kinds(relay, self.g)
        self.g.planned_report(report_payload())  # a miner's report through the gateway route
        self.assertEqual(reports.pieces(), [encode_report(GENESIS, report_payload())])
        self.assertEqual(set(relay.kinds), {"report", "audit"})
        self.assertIs(audits.gateway, self.g)


class EarlyAckTest(Folder):
    def test_acknowledgement_is_checked_where_the_pledge_lives(self):
        from gold_audit_proof import EarlyAuditScope
        g = self.gateway()
        scope = EarlyAuditScope(GENESIS, ANCHOR, REQUEST, OWNER, AUDITOR)
        nonce = "9a" * 32
        identity = GoldReport(GENESIS, REQUEST, RANGE, ROUND, OWNER, "11" * 32, "12" * 32).identity[::-1].hex()
        challenge = scope.acknowledgement(scope.digest("SEAL", nonce), identity)

        class Store:
            database = g.database
            deadline = None
            pending = scope

            def pending_scope(self, chain, request):
                return self.pending

            @staticmethod
            def _record(db, record_scope):
                return nonce, None, None

            def ticket_deadline(self, chain, request):
                return self.deadline

        broker = SimpleNamespace(store=Store(), verify=lambda owner, sig, value: sig == sign(address_of(owner), value))
        g.early_audit_challenges = broker
        kind = ReportKind(g, clock=lambda: 5_000)
        good = report_payload(early_ack=sign(address_of(OWNER), challenge))
        self.assertIs(kind.verify(encode_report(GENESIS, good)), True)
        self.assertIs(kind.verify(encode_report(GENESIS, report_payload(early_ack=sign("x", challenge)))), False)
        self.assertIs(kind.verify(encode_report(GENESIS, report_payload())), False)  # the acknowledgement is required
        broker.store.deadline = 4_000
        self.assertEqual(kind.verify(encode_report(GENESIS, good)), STALE)  # the ticket's hour is over
        broker.store.pending = None  # another node issued the ticket: checked there
        self.assertIs(kind.verify(encode_report(GENESIS, report_payload(early_ack=sign("x", challenge)))), True)


class StoredEarlyReportTest(Folder):
    """Gap 2: under early audit, the owner's acknowledgement is kept with the staged report, so a node
    announces its staged reports again after a restart, byte for byte."""

    ACK = sign(address_of(OWNER), "acknowledgement")

    def early_gateway(self, name="a"):
        g = self.gateway(name)
        with closing(sqlite3.connect(g.database)) as db, db:  # the early audit store RecentGoldReports reads
            db.execute("""CREATE TABLE IF NOT EXISTS challenges (chain TEXT, request TEXT, head TEXT, owner TEXT,
                          report TEXT, receipt BLOB, audit_deadline INTEGER, audit_relaunch INTEGER)""")
        acknowledged = []
        g.early_audit_challenges = SimpleNamespace(
            acknowledge=lambda head, claim, signature: acknowledged.append(signature) or {"report": "x"})
        g.acknowledged = acknowledged
        g.gold_settlement = PlannedGoldSettlement(g, g.database)
        g.planned_report = g.gold_settlement.stage_report  # the gateway's own staging
        return g

    def rows(self, g, table):
        with closing(sqlite3.connect(g.database)) as db:
            return db.execute(f"SELECT * FROM {table}").fetchall()

    def test_a_restarted_node_announces_its_staged_early_reports(self):
        g = self.early_gateway()
        payload = report_payload(early_ack=self.ACK)
        ReportKind(g).watch(g.planned_report)(payload)  # a miner's report, staged and verified
        self.assertEqual(g.acknowledged, [self.ACK])
        self.assertEqual(self.rows(g, "compact_gold_report_acks"), [(GENESIS, REQUEST, self.ACK)])
        restarted = ReportKind(g)  # nothing in memory
        self.assertEqual(restarted.pieces(), [encode_report(GENESIS, payload)])  # the miner's exact piece
        g.head, g.height = "a2" * 32, 11
        g.blocks["a2" * 32] = 11
        self.assertEqual(restarted.pieces(), [])  # signed on an older head

    def test_staging_again_keeps_the_first_acknowledgement(self):
        g = self.early_gateway()
        g.gold_settlement.stage_report(report_payload(early_ack=self.ACK))
        g.gold_settlement.stage_report(report_payload(early_ack=sign(address_of(OWNER), "another")))
        self.assertEqual(self.rows(g, "compact_gold_report_acks"), [(GENESIS, REQUEST, self.ACK)])

    def test_a_report_staged_before_the_table_is_announced_only_without_early_audit(self):
        g = self.early_gateway()
        with closing(sqlite3.connect(g.database)) as db, db:  # as an older engine left it: no acknowledgement
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                       (GENESIS, REQUEST, ANCHOR, f"{RANGE:016x}", ROUND, OWNER, "11" * 32, "12" * 32, HEAD,
                        report_payload()["signature"]))
        self.assertEqual(ReportKind(g).pieces(), [])
        g.early_audit_challenges = None
        self.assertEqual(ReportKind(g).pieces(), [encode_report(GENESIS, report_payload())])

    def test_the_migration_keeps_existing_reports_and_retires_acks_with_them(self):
        g = self.gateway()
        with closing(sqlite3.connect(g.database)) as db, db:  # the store before this change
            db.execute("""CREATE TABLE compact_gold_reports (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, plan_anchor TEXT NOT NULL,
                range_hex TEXT NOT NULL, round INTEGER NOT NULL, actor_script TEXT NOT NULL,
                count_root TEXT NOT NULL, scientific_root TEXT NOT NULL,
                parent TEXT NOT NULL, signature TEXT NOT NULL, PRIMARY KEY(genesis,request_id))""")
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                       (GENESIS, REQUEST, ANCHOR, "07", ROUND, OWNER, "11" * 32, "12" * 32, HEAD, "sig"))
        settlement = PlannedGoldSettlement(g, g.database)
        PlannedGoldSettlement(g, g.database)  # opening it again changes nothing
        self.assertEqual(len(self.rows(g, "compact_gold_reports")), 1)
        self.assertEqual(len(self.rows(g, "compact_gold_reports")[0]), 10)  # its columns are unchanged
        with closing(sqlite3.connect(settlement.database)) as db, db:
            db.execute("INSERT INTO compact_gold_report_acks VALUES (?,?,?)", (GENESIS, REQUEST, self.ACK))
            db.execute("DELETE FROM compact_gold_reports WHERE request_id=?", (REQUEST,))  # e.g. archived at its hour
        self.assertEqual(self.rows(g, "compact_gold_report_acks"), [])


class AuditVerdictTest(Folder):
    def setUp(self):
        super().setUp()
        self.g = self.gateway()
        self.kind = AuditKind(self.g, clock=lambda: 5_000)

    def piece(self, job=None, signature=None):
        job = job or audit_job()
        return encode_audit(GENESIS, job, signature or audit_signature(job))

    def test_encoding_is_canonical(self):
        job = audit_job()
        self.assertEqual(decode_audit(self.piece()), (GENESIS, job, audit_signature(job)))
        with self.assertRaises(ValueError):
            decode_audit(self.piece() + b" ")

    def test_valid_offer(self):
        self.assertIs(self.kind.verify(self.piece()), True)

    def test_forged_and_malformed_offers(self):
        job = audit_job()
        cases = [
            self.piece(signature=audit_signature(audit_job(slot=1))),
            self.piece(signature=audit_signature(job, owner=AUDITOR)),
            encode_audit("70" * 32, job, audit_signature(job)),
            self.piece(audit_job(salts=["01" * 32] * 3)),
            self.piece(audit_job(slot=2)),
            self.piece(audit_job(salts=["01" * 32] * 4)),  # not the report's centile profile
            self.piece(audit_job(open=True, reassign=True)),  # an open offer must name its owner
            encode_audit(GENESIS, job, "bad signature"),
        ]
        for piece in cases:
            self.assertIs(self.kind.verify(piece), False, piece[:120])

    def test_unknown_report_block_is_judged_later(self):
        del self.g.blocks[REPORT_BLOCK]
        self.assertIsNone(self.kind.verify(self.piece()))

    def test_offer_past_its_hour_is_stale(self):
        self.g.early_audit_challenges = object()
        with closing(sqlite3.connect(self.g.database)) as db, db:
            db.execute("""CREATE TABLE challenges (chain TEXT, request TEXT, head TEXT, owner TEXT, report TEXT,
                          receipt BLOB, audit_deadline INTEGER, audit_relaunch INTEGER)""")
            db.execute("INSERT INTO challenges VALUES (?,?,?,?,?,NULL,4000,NULL)",
                       (GENESIS, REQUEST, SEED_BLOCK, OWNER, REPORT_BLOCK))
        job = audit_job(early=True, open=True, reassign=True, auditor=OWNER, salts=[])
        self.assertEqual(self.kind.verify(self.piece(job)), STALE)
        self.assertEqual(AuditKind(self.g, clock=lambda: 3_000).verify(self.piece(job)), True)

    def test_delivery_reaches_the_audit_store_and_is_announced(self):
        self.kind.deliver(self.piece())
        self.assertEqual(self.g.slots(), [(REQUEST, AUDITOR, audit_signature(audit_job()))])
        self.assertEqual(self.kind.pieces(), [self.piece()])

    def test_forged_delivery_is_refused_by_the_store(self):
        with self.assertRaises(InvalidScope):
            self.kind.deliver(self.piece(signature=audit_signature(audit_job(slot=1))))
        self.assertEqual(self.g.slots(), [])


class Core:
    """A Core without neighbours, for registry tests."""

    def call(self, method, args):
        if method == "getpgnworkpeers":
            return []
        raise AssertionError(method)


class MeshCore:
    """One node's Core linked to several neighbours; messages are pumped by the test."""

    def __init__(self):
        self.links = {}  # neighbour id here -> (neighbour core, this node's id there)
        self.offers, self.replies = deque(), deque()

    def call(self, method, args):
        if method == "getpgnworkpeers":
            return sorted(self.links)
        if method == "pgnworksend":
            peer, identity, reply, payload = args
            assert is_relay_frame(payload)
            other, back = self.links[peer]
            (other.replies if reply else other.offers).append({"peer": back, "id": identity, "payload": payload})
            return True
        raise AssertionError(method)


class Node:
    def __init__(self, gateway):
        self.gateway = gateway
        self.core = MeshCore()
        self.router = ReplyRouter(self.core)
        self.relay = NeighbourRelay(self.core, self.router, lambda: None)
        self.reports, self.audits = register_report_kinds(self.relay, gateway)

    def pump(self):
        while self.core.offers:
            message = self.core.offers.popleft()
            answer = self.relay.offer(message["peer"], message["id"], message["payload"])
            self.core.call("pgnworksend", [message["peer"], message["id"], True, answer])
        while self.core.replies:
            self.router.route(self.core.replies.popleft())
        self.relay.step(wait=0)


def link(a, b, id_of_a, id_of_b):
    a.core.links[id_of_b] = (b.core, id_of_a)
    b.core.links[id_of_a] = (a.core, id_of_b)


class TravelTest(Folder):
    def line(self, *, trust_a=False):
        a = Node(self.gateway("a", trust_all=trust_a))
        b, c = Node(self.gateway("b")), Node(self.gateway("c"))
        link(a, b, 1, 2)
        link(b, c, 3, 4)
        return a, b, c

    @staticmethod
    def travel(*nodes):
        for _ in range(30):
            for node in nodes:
                node.pump()

    def test_a_report_travels_a_to_b_to_c(self):
        a, b, c = self.line()
        a.gateway.planned_report(report_payload())  # staged at A by its miner
        self.travel(a, b, c)
        self.assertEqual([b.gateway.staged, c.gateway.staged], [[report_payload()]] * 2)
        self.assertEqual((b.relay.stats["report_in"], c.relay.stats["report_in"]), (1, 1))
        self.assertEqual(a.relay.stats["report_held"], 1)

    def test_an_audit_offer_travels_a_to_b_to_c(self):
        a, b, c = self.line()
        job = audit_job()
        a.gateway.compact_audit_offer({"head_hash": HEAD, "job": job, "signature": audit_signature(job)})
        self.travel(a, b, c)
        expected = [(REQUEST, AUDITOR, audit_signature(job))]
        self.assertEqual([b.gateway.slots(), c.gateway.slots()], [expected, expected])
        self.assertEqual((b.relay.stats["audit_in"], c.relay.stats["audit_in"]), (1, 1))

    def test_a_forged_report_stops_at_b_with_a_strike(self):
        a, b, c = self.line(trust_a=True)  # A's check is fooled; B's is not
        a.gateway.planned_report(report_payload(signature=report_payload(count_root="13" * 32)["signature"]))
        self.travel(a, b, c)
        self.assertEqual((b.gateway.staged, c.gateway.staged), ([], []))
        self.assertEqual(b.relay.relay.stats["invalid"], 1)
        self.assertEqual(len(b.relay.relay._peers[1].strikes), 1)
        self.assertEqual(b.relay.relay.snapshot()["pieces"], 0)

    def test_a_forged_audit_offer_stops_at_b_with_a_strike(self):
        a, b, c = self.line(trust_a=True)
        job = audit_job()
        a.gateway.compact_audit_offer({"head_hash": HEAD, "job": job, "signature": audit_signature(audit_job(slot=1))})
        self.travel(a, b, c)
        self.assertEqual((b.gateway.slots(), c.gateway.slots()), ([], []))
        self.assertEqual(b.relay.relay.stats["invalid"], 1)
        self.assertEqual(len(b.relay.relay._peers[1].strikes), 1)

    def test_a_stale_report_is_refused_without_strike(self):
        a, b, c = self.line()
        a.gateway.planned_report(report_payload())
        b.gateway.head, b.gateway.height = "a2" * 32, 11  # B already has the next block
        b.gateway.blocks["a2" * 32] = 11
        self.travel(a, b, c)
        self.assertEqual((b.gateway.staged, c.gateway.staged), ([], []))
        self.assertEqual((b.relay.relay.stats["stale"], b.relay.relay.stats["invalid"]), (1, 0))
        self.assertEqual(len(b.relay.relay._peers[1].strikes), 0)

    def test_a_report_on_an_unknown_head_waits_without_strike(self):
        a, b, c = self.line()
        a.gateway.planned_report(report_payload())
        del b.gateway.blocks[HEAD]
        b.gateway.head, b.gateway.height = OLD_HEAD, 9  # B has not received A's head yet
        self.travel(a, b, c)
        self.assertEqual(b.gateway.staged, [])
        self.assertEqual(b.relay.relay.stats["invalid"], 0)
        self.assertEqual(len(b.relay.relay._peers[1].strikes), 0)


class EngineWiringTest(unittest.TestCase):
    def test_kinds_are_registered_only_beside_the_opt_in_relay(self):
        text = (SOURCE / "src/engine/gold/gold_gateway_server.py").read_text(encoding="utf-8")
        start = text.index("if self.neighbour_relay:")
        block = text[start:text.index("discovery = Thread", start)]
        self.assertIn("register_report_kinds(self.relay, self.gateway)", block)
        self.assertEqual(text.count("register_report_kinds("), 1)
        import gold_gateway_server
        self.assertIs(gold_gateway_server.GoldGatewayServer.neighbour_relay, False)

    def test_gateway_without_compact_gold_carries_nothing(self):
        relay = NeighbourRelay(Core(), ReplyRouter(Core()), lambda: None)
        self.assertEqual(register_report_kinds(relay, SimpleNamespace(archive_free_gold=False, compact_audits=None)), [])
        self.assertEqual(relay.kinds, {})


class RosetteWakeTest(unittest.TestCase):
    def test_a_new_head_wakes_the_claims_refused_on_the_old_one(self):
        """Astra, 20 Dec 2026 (WIZZ zero-doublon12, blocks 15 to 60 s apart: two Golds passed while a refused claim
        waited up to 32 s for its next check): a new head wakes the waiting claims at once, under the relay's
        budget."""
        from relay_reports import RosetteKind
        tips, woken = ["aa" * 32], []
        queue = SimpleNamespace(sweep=lambda tip: None, revision=1, waiting=lambda limit: [])
        gateway = SimpleNamespace(genesis="00" * 32, _head=lambda: dict(ready=True, head_hash=tips[0]),
                                  gold_settlement=SimpleNamespace(rosettes=queue))
        kind = RosetteKind(gateway, wake=woken.append)
        self.assertEqual(kind.wake_keys(b"any"), ({("head",)}, ()))
        kind.pieces()
        kind.pieces()
        tips[0] = "bb" * 32
        kind.pieces()
        self.assertEqual(woken, [(("head",),), (("head",),)], "once per new head")


if __name__ == "__main__":
    unittest.main(verbosity=2)
