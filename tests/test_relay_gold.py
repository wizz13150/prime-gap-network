"""Plan 81, section 16: Gold candidates, Gold receipts and audit payment votes travel neighbour to neighbour.

Three nodes in a line, A - B - C (C has no link to A). Each node runs the real
NeighbourRelay with the kinds of relay_gold, a real PlannedGoldSettlement (with
its CompactReceiptQueue) on its own database, the gateway path's own
planned_gold_work and stage_compact_receipts, and a real AuditPayments. Only
Core is faked: blocks, getpgnscientificwork, getpgncompactreceipts and
verifymessage.

For each kind: a valid piece travels A to B to C and reaches the store a
gateway would have used; a forged one stops at B with a strike; one out of time
is refused without a strike (STALE); one citing a block B has not received
waits (None).
"""
from base64 import b64encode
from collections import deque
from contextlib import closing
from hashlib import sha256
import json
from pathlib import Path
import sqlite3
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
from audit_payments import AuditPayments, PaymentRound
from gold_audit_proof import CLAIM_TAG, receipt_batch
from horizon_gold_proof import push
from light_gateway import CoreObservationError, HeadChanged, InvalidScope
from native_work_transport import ReplyRouter
from neighbour_relay import NeighbourRelay
from planned_gold_settlement import PlannedGoldSettlement
from planned_work_gateway import PlannedWorkGateway
import relay_gold
from relay_gold import (BatchKind, GoldKind, PlacedBatchKind, PlacedChunkKind, ReceiptKind, VoteKind, add_gold_kinds, decode_piece,
                        encode_piece)
from work_relay import STALE, is_relay_frame

GENESIS = "7f" * 32
HEAD = "a1" * 32        # the head every node is on, unless a test moves one
OLD_HEAD = "a0" * 32    # its parent, known everywhere
NEW_HEAD = "a2" * 32    # a block only some nodes have
REQUEST = "c3" * 32
ROOT = "d4" * 32
APPROVAL = "e5" * 32
PLAN_A = "0014" + "11" * 20
PLAN_B = "0014" + "22" * 20
OUTSIDER = "0014" + "99" * 20
SETTLED_MESSAGE = "Gold audit receipt is stale, invalid or already settled"


def gold_payload(head=HEAD, lower="1000003", gap="1532"):
    return {"head_hash": head, "request_id": REQUEST, "commitment": ROOT, "scientific_root": ROOT,
            "gold_candidate": {"lower_prime": lower, "gap": gap}}


def sign(actor, challenge):
    return b64encode(sha256((actor + challenge).encode("ascii")).digest()).decode("ascii")


def claim_hex(request):
    """A compact Gold claim envelope naming request (Core checks the rest)."""
    return (b"\x6a" + push(CLAIM_TAG) + push(bytes.fromhex(request)[::-1] + b"\x01" * 8)).hex()


def stage_report(node, request, parent=HEAD, count="31" * 32, science="32" * 32, number=5):
    """A signed report as stage_report leaves it in the store (the report kind carries it between nodes)."""
    with closing(sqlite3.connect(node.gateway.gold_settlement.database)) as db, db:
        db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                   (GENESIS, request, "b2" * 32, f"{number:016x}", 3, PLAN_A, count, science, parent, "sig"))


def batch_tables(node):
    with closing(sqlite3.connect(node.gateway.gold_settlement.database)) as db:
        return (db.execute("SELECT parent,winner,root,block FROM compact_gold_batches ORDER BY winner").fetchall(),
                db.execute("""SELECT parent,winner,request_id,position,path FROM compact_gold_batch_members
                              ORDER BY winner,position""").fetchall())


def relayed(node):
    with closing(sqlite3.connect(node.gateway.gold_settlement.database)) as db:
        return [(parent, root, winner, json.loads(members)) for parent, root, winner, members in db.execute(
            "SELECT parent,root,winner,members FROM compact_gold_relayed_batches ORDER BY root")]


def receipt_entry(request):
    return bytes.fromhex(request)[::-1] + b"\x07" * 80


class RpcError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


class Truth:
    """What every Core of the test network agrees on."""

    def __init__(self):
        self.receipts = {}      # receipt hex -> [(request, entry)]
        self.settled = set()    # receipt hex settled on the chain
        self.claimed = set()    # Gold lower primes already claimed on the active chain


class FakeGateway:
    """The gateway surface relay_gold uses; the Gold and receipt paths are the gateway's own code."""

    archive_free_gold = True
    early_audit_challenges = None
    planned_gold_work = PlannedWorkGateway.planned_gold_work
    stage_compact_receipts = PlannedWorkGateway.stage_compact_receipts

    def __init__(self, truth, database, *, head=HEAD, known=(OLD_HEAD, HEAD)):
        self.genesis, self.truth = GENESIS, truth
        self.head, self.ready, self.known = head, True, set(known)
        self.core_refuses = False
        self.rpc = SimpleNamespace(call=self._native)
        self.gold_settlement = PlannedGoldSettlement(self, str(database))
        self.work_signer = None

    def _head(self):
        return {"genesis": GENESIS, "head_hash": self.head, "head_height": 10, "ready": self.ready}

    def _ready_head(self, expected, operation):
        head = self._head()
        if expected is not None and expected != head["head_hash"]:
            raise HeadChanged("Expected head is no longer current")
        if not head["ready"]:
            raise CoreObservationError("Core is not ready for " + operation)
        return head

    def _call(self, method, args=None):
        if method == "getblockheader":
            if args[0] not in self.known:
                raise CoreObservationError("Core read getblockheader failed")
            return {"hash": args[0], "confirmations": 1}
        if method == "getpgnscientificwork":
            if self.core_refuses:
                raise CoreObservationError("Core read getpgnscientificwork failed")
            request, root, _, _, _, candidate = args
            work = {"schema": "PGN_NATIVE_SCIENTIFIC_WORK1", "parent": self.head, "request_id": request,
                    "genesis": GENESIS, "accepted": False, "report_root": root, "gold_candidate": candidate,
                    "height": 11}
            if candidate["lower_prime"] in self.truth.claimed:
                work["claimed_gold_block"] = "f6" * 32
            return work
        raise AssertionError(method)

    def _native(self, method, args):
        assert method == "getpgncompactreceipts" and args[1] == "script"
        head, _, receipt = args
        if receipt in self.truth.settled:
            raise RpcError(-25, SETTLED_MESSAGE)
        if receipt not in self.truth.receipts:
            raise RpcError(-1, "Core cannot read it now")
        return {"genesis": GENESIS, "head_hash": head,
                "entries": [{"request_id": request, "entry": entry.hex()}
                            for request, entry in self.truth.receipts[receipt]]}

    def publications(self):
        with closing(sqlite3.connect(self.gold_settlement.database)) as db:
            return db.execute("SELECT request_id,parent,root FROM genesis_gold_publications").fetchall()

    def receipts(self):
        with closing(sqlite3.connect(self.gold_settlement.database)) as db:
            return db.execute("SELECT request_id,entry FROM compact_gold_receipts").fetchall()


class Signer:
    def __init__(self, script):
        self.script, self.honest = script, True

    def sign(self, actor, challenge):
        return sign(actor, challenge)

    def verify(self, actor, signature, challenge):
        return self.honest and signature == sign(actor, challenge)


class MeshCore:
    """One node's Core with its Work neighbours; messages are pumped by the test."""

    def __init__(self, ident, network):
        self.id, self.network, self.links = ident, network, []
        self.offers, self.replies = deque(), deque()

    def call(self, method, args):
        if method == "getpgnworkpeers":
            return list(self.links)
        if method == "pgnworksend":
            peer, identity, reply, payload = args
            assert peer in self.links and is_relay_frame(payload)
            message = {"peer": self.id, "id": identity, "payload": payload}
            other = self.network[peer]
            (other.replies if reply else other.offers).append(message)
            return True
        raise AssertionError(method)


class Node:
    def __init__(self, ident, network, truth, folder, *, signer=PLAN_A):
        self.core = network[ident] = MeshCore(ident, network)
        self.router = ReplyRouter(self.core)
        self.relay = NeighbourRelay(self.core, self.router, lambda: None)
        self.gateway = FakeGateway(truth, Path(folder) / f"node{ident}.sqlite")
        self.gateway.work_signer = Signer(signer)
        self.payments = AuditPayments(self.gateway, peers=lambda: ())
        self.payments.round = self.open_round()
        self.names = add_gold_kinds(self.relay, self.gateway, self.payments)

    def open_round(self, head=HEAD, actors=(PLAN_A, PLAN_B)):
        proposal = SimpleNamespace(genesis=GENESIS, approval_work=APPROVAL, parent=head, page=0)
        current = PaymentRound(self.gateway._head() | {"head_hash": head}, proposal, actors)
        own = self.gateway.work_signer.script
        if own in actors:
            current.votes[own] = sign(own, current.challenge(own))
        return current

    def kind(self, name):
        return self.relay.kinds[name]

    def pump(self):
        while self.core.offers:
            message = self.core.offers.popleft()
            answer = self.relay.offer(message["peer"], message["id"], message["payload"])
            self.core.call("pgnworksend", [message["peer"], message["id"], True, answer])
        while self.core.replies:
            self.router.route(self.core.replies.popleft())
        self.relay.step(wait=0)


class Line(unittest.TestCase):
    """A - B - C."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.truth, network = Truth(), {}
        self.a = Node(1, network, self.truth, folder.name, signer=PLAN_A)
        self.b = Node(2, network, self.truth, folder.name, signer=OUTSIDER)
        self.c = Node(3, network, self.truth, folder.name, signer=OUTSIDER)
        self.a.core.links, self.b.core.links, self.c.core.links = [2], [1, 3], [2]

    def travel(self, rounds=30):
        for _ in range(rounds):
            for node in (self.a, self.b, self.c):
                node.pump()

    def later(self, seconds):
        """Move every relay's clock on, so pieces it could not judge yet are checked again."""
        for node in (self.a, self.b, self.c):
            clock = node.relay.relay.clock
            node.relay.relay.clock = lambda clock=clock: clock() + seconds

    def stats(self, node):
        return node.relay.relay.stats

    def strikes(self, node, peer):
        return len(node.relay.relay._peers[peer].strikes)

    def liar(self, node, name):
        """A node whose own check of one kind accepts anything: it sends what it is given."""
        node.kind(name).verify = lambda data: True


class EncodingTest(unittest.TestCase):
    def test_pieces_are_canonical_and_of_this_network(self):
        data = encode_piece({"genesis": GENESIS, "b": 1, "a": "x"})
        self.assertEqual(data, b'{"a":"x","b":1,"genesis":"' + GENESIS.encode() + b'"}')
        self.assertEqual(decode_piece(data, GENESIS, frozenset({"genesis", "a", "b"})), {"a": "x", "b": 1})
        for bad in (b'{"genesis":"%s","b":1,"a":"x"}' % GENESIS.encode(),        # key order
                    b'{"a": "x","b":1,"genesis":"%s"}' % GENESIS.encode(),       # spacing
                    b'{"a":"x","b":1}', b"[]", b"\xff", b""):
            with self.assertRaises(ValueError):
                decode_piece(bad, GENESIS, frozenset({"genesis", "a", "b"}))
        with self.assertRaises(ValueError):
            decode_piece(data, "00" * 32, frozenset({"genesis", "a", "b"}))
        with self.assertRaises(ValueError):
            encode_piece({"genesis": GENESIS, "blob": "0" * relay_gold.MAX_PAYLOAD})

    def test_payload_limit_is_under_the_core_frame(self):
        self.assertLessEqual(relay_gold.MAX_PAYLOAD, 60 * 1024)


class RegistrationTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.folder = folder.name

    def test_five_kinds_and_local_candidates_are_observed(self):
        node = Node(1, {}, Truth(), self.folder)
        self.assertEqual(node.names, ["batch", "placed-batch", "placed-chunk", "gold", "receipt", "vote"])
        # a batch before its claim
        self.assertEqual(list(node.relay.kinds), ["batch", "placed-batch", "placed-chunk", "gold", "receipt", "vote"])
        node.gateway.planned_gold_work(gold_payload())
        self.assertEqual(node.kind("gold").pieces(), [node.kind("gold").encode(gold_payload())])
        node.gateway.head = NEW_HEAD  # the parent passed: no longer announced
        self.assertEqual(node.kind("gold").pieces(), [])

    def test_without_block_only_gold_only_votes_travel(self):
        relay = NeighbourRelay(MeshCore(1, {}), ReplyRouter(MeshCore(1, {})), lambda: None)
        gateway = SimpleNamespace(genesis=GENESIS, archive_free_gold=False, gold_settlement=object())
        self.assertEqual(add_gold_kinds(relay, gateway, payments=SimpleNamespace(round=None)), ["vote"])
        self.assertEqual(add_gold_kinds(NeighbourRelay(MeshCore(1, {}), ReplyRouter(MeshCore(1, {})),
                                                       lambda: None), gateway), [])

    def test_engine_registers_the_kinds_only_with_the_relay(self):
        text = (SOURCE / "src/engine/gold/gold_gateway_server.py").read_text(encoding="utf-8")
        wiring = text[text.index("self.gateway.audit_payment_votes = payments.exchange"):]
        self.assertTrue(wiring.split("\n")[1].strip().startswith("if self.relay is not None:"))
        self.assertIn("add_gold_kinds(self.relay, self.gateway, payments)", wiring.split("\n")[3])


class GoldTravelTest(Line):
    def test_a_candidate_travels_to_the_publication_store_of_every_node(self):
        self.a.gateway.planned_gold_work(gold_payload())
        self.travel()
        for node in (self.a, self.b, self.c):
            self.assertEqual(node.gateway.publications(), [(REQUEST, HEAD, ROOT)])
        self.assertEqual((self.b.relay.stats["gold_in"], self.c.relay.stats["gold_in"]), (1, 1))
        self.assertEqual(self.a.relay.stats["gold_held"], 1)
        # B announces it to C, never back to A
        self.assertEqual(self.stats(self.a)["received"], 0)

    def test_a_forged_candidate_stops_at_the_neighbour_with_a_strike(self):
        self.liar(self.a, "gold")
        self.a.kind("gold").hold(gold_payload(gap="0"))
        self.travel()
        self.assertEqual(self.b.gateway.publications(), [])
        self.assertEqual(self.stats(self.b)["invalid"], 1)
        self.assertEqual(self.strikes(self.b, 1), 1)
        self.assertEqual(self.c.gateway.publications(), [])
        self.assertEqual(self.c.relay.stats["gold_in"], 0)

    def test_a_candidate_on_a_passed_parent_is_stale_without_strike(self):
        self.b.gateway.head, self.b.gateway.known = NEW_HEAD, {OLD_HEAD, HEAD, NEW_HEAD}
        self.a.gateway.planned_gold_work(gold_payload())
        self.travel()
        self.assertEqual(self.b.gateway.publications(), [])
        self.assertEqual((self.stats(self.b)["stale"], self.stats(self.b)["invalid"]), (1, 0))
        self.assertEqual(self.strikes(self.b, 1), 0)

    def test_a_candidate_on_an_unknown_block_waits(self):
        self.a.gateway.head, self.a.gateway.known = NEW_HEAD, {OLD_HEAD, HEAD, NEW_HEAD}
        self.a.gateway.planned_gold_work(gold_payload(head=NEW_HEAD))
        self.travel()
        self.assertEqual(self.b.gateway.publications(), [])
        self.assertGreaterEqual(self.stats(self.b)["not_yet"], 1)
        self.assertEqual((self.stats(self.b)["invalid"], self.stats(self.b)["stale"]), (0, 0))
        self.assertEqual(self.strikes(self.b, 1), 0)

    def test_verdicts(self):
        kind = self.b.kind("gold")
        self.assertIs(kind.verify(kind.encode(gold_payload())), True)
        self.assertIs(kind.verify(kind.encode(gold_payload(lower="01"))), False)   # validate_gold_candidate
        self.assertIs(kind.verify(kind.encode({**gold_payload(), "commitment": "e7" * 32})), False)  # prepare
        self.assertIs(kind.verify(b'{"genesis":"' + b"00" * 32 + b'"}'), False)
        self.truth.claimed.add("1000003")
        self.assertEqual(kind.verify(kind.encode(gold_payload())), STALE)           # already claimed
        self.truth.claimed.clear()
        self.b.gateway.core_refuses = True
        self.assertIsNone(kind.verify(kind.encode(gold_payload())))                 # Core cannot answer now
        self.b.gateway.core_refuses, self.b.gateway.ready = False, False
        self.assertIsNone(kind.verify(kind.encode(gold_payload())))                 # not ready
        self.b.gateway.ready = True
        claim = {**gold_payload(), "claim": "6a" * 40}
        self.assertIsNone(kind.verify(kind.encode(claim)))  # its report batch was prepared at another node


REQUEST_2 = "c5" * 32
REQUEST_3 = "c7" * 32


class BatchTravelTest(Line):
    """Gap 1: a Gold claim is judged against its report batch; the batch travels, so every node can judge it.
    A received batch is kept apart: it judges claims on its root, never becomes this node's own batch."""

    NONE = ([], [])

    def stage_everywhere(self, *requests, nodes=None):
        for node in nodes or (self.a, self.b, self.c):
            for request in requests:
                stage_report(node, request)

    def prepare(self, node, winner=REQUEST):
        return node.gateway.gold_settlement.batches.prepare({"head_hash": HEAD, "request_id": winner})["commitment"]

    def prepare_at_a(self, winner=REQUEST):
        return self.prepare(self.a, winner)

    def members(self, node, winner=REQUEST):
        return [[request, "31" * 32, "32" * 32] for _, w, request, _, _ in batch_tables(node)[1] if w == winner]

    def claim(self, root, request=REQUEST):
        return {**gold_payload(), "request_id": request, "commitment": root, "claim": claim_hex(request)}

    def test_a_batch_travels_and_every_node_judges_its_claim(self):
        self.stage_everywhere(REQUEST, REQUEST_2)
        root = self.prepare_at_a()
        claim = self.a.kind("gold").encode(self.claim(root))
        self.assertIsNone(self.c.kind("gold").verify(claim))  # before: C cannot judge it
        self.travel()
        for node in (self.b, self.c):
            self.assertEqual(relayed(node), [(HEAD, root, REQUEST, self.members(self.a))])
            self.assertEqual(batch_tables(node), self.NONE)  # kept apart, not this node's own batch
            self.assertEqual(node.relay.stats["batch_in"], 1)
            self.assertIs(node.kind("gold").verify(claim), True)
        # B's own preparation still builds from B's own staged reports.
        self.assertEqual(self.prepare(self.b, REQUEST_2), root)  # the same reports give the same root
        self.assertEqual(batch_tables(self.b)[0], [(HEAD, REQUEST_2, root, None)])

    def test_the_claim_itself_then_travels_to_every_publication_store(self):
        self.stage_everywhere(REQUEST, REQUEST_2)
        root = self.prepare_at_a()
        self.a.gateway.planned_gold_work(self.claim(root))
        self.travel()
        self.later(2)  # a claim that came with its batch is judged again once the batch is kept
        self.travel()
        for node in (self.a, self.b, self.c):
            self.assertEqual(node.gateway.publications(), [(REQUEST, HEAD, root)])
        self.assertEqual((self.b.relay.stats["gold_in"], self.c.relay.stats["gold_in"]), (1, 1))

    def test_a_partial_batch_from_a_neighbour_never_becomes_this_nodes_batch(self):
        self.stage_everywhere(REQUEST, nodes=(self.a,))            # A lacks REQUEST_2's report
        self.stage_everywhere(REQUEST, REQUEST_2, nodes=(self.b,))
        partial = self.prepare_at_a()                               # true, but only REQUEST
        self.travel()
        self.assertEqual([root for _, root, _, _ in relayed(self.b)], [partial])  # arrived first
        full = self.prepare(self.b)  # the honest Gold of REQUEST, prepared at B
        self.assertNotEqual(full, partial)
        self.assertEqual(batch_tables(self.b)[0], [(HEAD, REQUEST, full, None)])
        self.assertEqual([request for _, _, request, _, _ in batch_tables(self.b)[1]], [REQUEST, REQUEST_2])
        self.assertEqual(self.prepare(self.b, REQUEST_2), full)  # contenders join B's own snapshot
        gold = self.b.kind("gold")
        self.assertIs(gold.verify(gold.encode(self.claim(full))), True)
        self.assertIs(gold.verify(gold.encode(self.claim(partial))), True)  # A's claim is still judged
        self.assertIs(gold.verify(gold.encode(self.claim("e7" * 32))), None)  # no batch with that root here
        self.assertIs(gold.verify(gold.encode(self.claim(partial, REQUEST_2))), None)  # not in that batch
        batches = self.b.gateway.gold_settlement.batches
        with self.assertRaises(InvalidScope):  # submitting a Gold here needs this node's own batch
            batches.require((GENESIS, HEAD, REQUEST), partial)
        batches.require((GENESIS, HEAD, REQUEST), full)
        # A batch arriving after B's own is kept apart the same way.
        late = self.b.kind("batch")
        piece = late.encode(HEAD, REQUEST, partial, [[REQUEST, "31" * 32, "32" * 32]])
        self.assertIs(late.verify(piece), True)
        self.assertEqual(batch_tables(self.b)[0], [(HEAD, REQUEST, full, None)])

    def test_a_forged_batch_stops_at_the_neighbour_with_a_strike(self):
        self.stage_everywhere(REQUEST, REQUEST_2)
        root = self.prepare_at_a()
        kind = self.a.kind("batch")
        forged = kind.encode(HEAD, REQUEST, "e7" * 32, self.members(self.a))
        self.liar(self.a, "batch")
        kind.pieces = lambda: [forged]
        self.travel()
        self.assertEqual((batch_tables(self.b), relayed(self.b)), (self.NONE, []))
        self.assertEqual((self.stats(self.b)["invalid"], self.strikes(self.b, 1)), (1, 1))
        self.assertEqual((relayed(self.c), self.c.relay.stats["batch_in"]), ([], 0))
        self.assertIsNone(self.b.kind("gold").verify(self.a.kind("gold").encode(self.claim(root))))

    def test_a_batch_waits_for_its_reports_without_strike(self):
        self.stage_everywhere(REQUEST, REQUEST_2, nodes=(self.a,))
        self.stage_everywhere(REQUEST, nodes=(self.b, self.c))  # REQUEST_2's report has not reached B
        self.prepare_at_a()
        self.travel()
        self.assertEqual(relayed(self.b), [])
        self.assertGreaterEqual(self.stats(self.b)["not_yet"], 1)
        self.assertEqual((self.stats(self.b)["invalid"], self.strikes(self.b, 1)), (0, 0))

    def test_a_batch_on_a_passed_parent_is_stale_without_strike(self):
        self.stage_everywhere(REQUEST, REQUEST_2)
        self.prepare_at_a()
        self.b.gateway.head, self.b.gateway.known = NEW_HEAD, {OLD_HEAD, HEAD, NEW_HEAD}
        self.travel()
        self.assertEqual(relayed(self.b), [])
        self.assertEqual((self.stats(self.b)["stale"], self.strikes(self.b, 1)), (1, 0))

    def test_verdicts(self):
        self.stage_everywhere(REQUEST, REQUEST_2, nodes=(self.a, self.b))
        root = self.prepare_at_a()
        members = self.members(self.a)
        kind = self.b.kind("batch")
        piece = kind.encode(HEAD, REQUEST, root, members)
        self.assertEqual(self.a.kind("batch").pieces(), [piece])
        self.assertIs(kind.verify(piece), True)
        for forged in (kind.encode(HEAD, REQUEST, "e7" * 32, members),             # another root
                       kind.encode(HEAD, REQUEST, root, members[::-1]),            # not in batch order
                       kind.encode(HEAD, REQUEST, root, [members[0], members[0]]),  # a report twice
                       kind.encode(HEAD, REQUEST_3, root, members),                # winner outside the batch
                       kind.encode(HEAD, REQUEST, root, []),
                       kind.encode(HEAD, REQUEST, root, [[REQUEST, "31" * 32]]),
                       kind.encode(HEAD, REQUEST, "xyz", members),
                       b'{"genesis":"' + b"00" * 32 + b'"}'):
            self.assertIs(kind.verify(forged), False, forged[:120])
        self.assertEqual(kind.verify(kind.encode(OLD_HEAD, REQUEST, root, members)), STALE)  # parent passed
        self.assertIsNone(kind.verify(kind.encode(NEW_HEAD, REQUEST, root, members)))       # block not here
        unknown = [*members, [REQUEST_3, "31" * 32, "32" * 32]]
        self.assertIsNone(kind.verify(kind.encode(HEAD, REQUEST, root, unknown)))           # report not here yet
        self.b.gateway.early_audit_challenges = object()
        self.assertEqual(kind.verify(piece), STALE)  # early audit keeps the winner alone
        self.b.gateway.early_audit_challenges = None
        with closing(sqlite3.connect(self.b.gateway.gold_settlement.database)) as db, db:
            db.execute("UPDATE compact_gold_reports SET count_root=? WHERE request_id=?", ("33" * 32, REQUEST_2))
        self.assertEqual(kind.verify(piece), STALE)  # its owner signed another report for this ticket
        with self.assertRaises(InvalidScope):
            kind.deliver(piece)
        self.assertEqual((batch_tables(self.b), relayed(self.b)), (self.NONE, []))

    def test_a_relayed_batch_is_announced_until_its_parent_passes(self):
        self.stage_everywhere(REQUEST, REQUEST_2, nodes=(self.a, self.b))
        self.prepare_at_a()
        piece = self.a.kind("batch").pieces()[0]
        self.b.kind("batch").deliver(piece)
        self.b.kind("batch").deliver(piece)  # kept once
        self.assertEqual(len(relayed(self.b)), 1)
        self.assertIs(self.b.kind("batch").verify(piece), True)
        self.assertEqual(BatchKind(self.b.gateway).pieces(), [piece])  # after a restart too, the same bytes
        self.b.gateway.head, self.b.gateway.known = NEW_HEAD, {OLD_HEAD, HEAD, NEW_HEAD}
        self.assertEqual(BatchKind(self.b.gateway).pieces(), [])
        self.assertEqual(relayed(self.b), [])  # expired with its parent

    def test_under_early_audit_the_winner_alone_travels(self):
        for node in (self.a, self.b, self.c):
            node.gateway.early_audit_challenges = object()
        self.stage_everywhere(REQUEST, REQUEST_2)
        root = self.prepare_at_a()
        self.travel()
        self.assertEqual(relayed(self.c), [(HEAD, root, REQUEST, [[REQUEST, "31" * 32, "32" * 32]])])


class PlacedBatchTravelTest(Line):
    """12 Dec 2026: the tickets of a miner carried by another miner's block were never audited, because its node
    never learned their place in that block's batch (BatchKind travels only before the block). A placed batch
    travels after the block, is checked against the root the block commits, and gives every node the places."""

    BLOCK = NEW_HEAD
    HEADERS = {HEAD: {"hash": HEAD, "confirmations": 2, "height": 10, "previousblockhash": OLD_HEAD},
               NEW_HEAD: {"hash": NEW_HEAD, "confirmations": 1, "height": 11, "previousblockhash": HEAD}}

    def setUp(self):
        super().setUp()
        self.roots, self.headers = {}, {key: dict(value) for key, value in self.HEADERS.items()}
        for node in (self.a, self.b, self.c):
            node.gateway.gold_settlement.batches.owned = lambda parent: True  # a chain that audits every report
            node.gateway._call = lambda method, args=None, node=node, plain=node.gateway._call: self.core(
                node, plain, method, args)
        for request in (REQUEST, REQUEST_2, REQUEST_3):
            stage_report(self.a, request)  # B and C never saw A's reports: they only see the block
        self.root = self.a.gateway.gold_settlement.batches.prepare(
            {"head_hash": HEAD, "request_id": REQUEST})["commitment"]
        with closing(sqlite3.connect(self.a.gateway.gold_settlement.database)) as db, db:
            self.a.gateway.gold_settlement.batches.accept(db, (GENESIS, HEAD, REQUEST), self.root, self.BLOCK, 11)
        self.roots[self.BLOCK] = self.root
        for node in (self.a, self.b, self.c):
            node.gateway.head, node.gateway.known = self.BLOCK, {OLD_HEAD, HEAD, self.BLOCK}

    def core(self, node, plain, method, args):
        if method == "getblockheader":
            if args[0] not in node.gateway.known or args[0] not in self.headers:
                raise CoreObservationError("Core read getblockheader failed")
            return dict(self.headers[args[0]])
        if method == "getblockhash":
            return {10: HEAD, 11: self.BLOCK}[args[0]]
        if method == "getblock":
            root = self.roots.get(args[0])
            script = node.gateway.gold_settlement.batches._ROOT_PREFIX + root if root else "6a00"
            return {"tx": [{"vout": [{"scriptPubKey": {"hex": "0014" + "00" * 20}}, {"scriptPubKey": {"hex": script}}]}]}
        return plain(method, args)

    def place(self, node, request):
        return node.gateway.gold_settlement.batches.report_place(request, PLAN_A, 11)

    def reports(self):
        return [[request, PLAN_A, "31" * 32, "32" * 32] for request in (REQUEST, REQUEST_2, REQUEST_3)]

    def test_the_place_of_every_ticket_reaches_every_node(self):
        expected = self.place(self.a, REQUEST_2)
        self.assertEqual(expected["block"], self.BLOCK)
        self.assertIsNone(self.place(self.c, REQUEST_2))  # before: C cannot open the audit of its ticket
        self.travel()
        for node in (self.b, self.c):  # C through B: B announces what it received
            for request in (REQUEST, REQUEST_2, REQUEST_3):
                self.assertEqual(self.place(node, request), self.place(self.a, request))
            self.assertEqual(node.relay.stats["placed-batch_in"], 1)
            self.assertEqual(batch_tables(node), BatchTravelTest.NONE)  # never this node's own batch

    def test_pieces_and_verdicts(self):
        kind = self.b.kind("placed-batch")
        piece = kind.encode(self.BLOCK, HEAD, self.root, self.reports())
        self.assertEqual(self.a.kind("placed-batch").pieces(), [piece])
        self.assertIs(kind.verify(piece), True)
        reports = self.reports()
        other = [*reports[:2], [REQUEST_3, PLAN_B, "31" * 32, "32" * 32]]
        for forged in (kind.encode(self.BLOCK, HEAD, "e7" * 32, reports),               # another root
                       kind.encode(self.BLOCK, HEAD, self.root, reports[:2]),           # a report left out
                       kind.encode(self.BLOCK, HEAD, self.root, other),                 # another owner
                       kind.encode(self.BLOCK, OLD_HEAD, self.root, reports),           # not the block's parent
                       kind.encode(self.BLOCK, HEAD, self.root, [[reports[0][0], "zz", *reports[0][2:]]]),
                       kind.encode(self.BLOCK, HEAD, self.root, [[*reports[0], 5]]),
                       encode_piece({"genesis": GENESIS, "block": self.BLOCK, "parent": HEAD, "root": self.root,
                                     "reports": reports[::-1]}),                        # not sorted
                       b'{"genesis":"' + b"00" * 32 + b'"}'):
            self.assertIs(kind.verify(forged), False, forged[-200:])
        self.roots[self.BLOCK] = "e8" * 32
        self.assertIs(PlacedBatchKind(self.c.gateway).verify(piece), False)  # the block commits another root
        self.roots[self.BLOCK] = self.root
        self.b.gateway.known.discard(self.BLOCK)
        self.assertIsNone(kind.verify(piece))  # its block is not here yet
        self.b.gateway.known.add(self.BLOCK)
        self.headers[self.BLOCK]["confirmations"] = -1
        self.assertIsNone(kind.verify(piece))  # side branch, still within depth
        self.headers[self.BLOCK]["confirmations"] = 1
        self.assertEqual(PlacedBatchKind(self.b.gateway, depth=0).verify(piece), True)
        self.headers[self.BLOCK]["height"] = 9 - 144
        self.assertEqual(kind.verify(piece), STALE)  # older than the announced window
        self.headers[self.BLOCK]["height"] = 11
        self.b.gateway.gold_settlement.batches.owned = lambda parent: False
        self.assertEqual(kind.verify(piece), STALE)  # a chain that keeps no places
        self.b.gateway.gold_settlement.batches.owned = lambda parent: True
        self.b.gateway.ready = False
        self.assertIsNone(kind.verify(piece))
        self.b.gateway.ready = True

    def test_a_batch_in_a_block_is_built_once(self):
        batches = self.a.gateway.gold_settlement.batches
        for name, kept in (("placed-batch", 1), ("placed-chunk", 0)):
            kind = self.a.kind(name)
            first = kind.pieces()
            self.assertEqual(len(first), kept)
            with mock.patch.object(batches, "placement_rows", side_effect=AssertionError("read again")):
                self.assertEqual(kind.pieces(), first)
            with mock.patch.object(batches, "own_placements", return_value=[]):  # its block left the branch
                self.assertEqual(kind.pieces(), [])

    def test_only_a_batch_that_gives_its_root_is_kept(self):
        batches, read = self.a.gateway.gold_settlement.batches, []
        rows = batches.placement_rows
        def altered(*args):
            read.append(args)
            return [(*row[:3], "ee" * 32, *row[4:]) for row in rows(*args)]
        with mock.patch.object(batches, "placement_rows", altered):
            for turn in (1, 2):
                self.assertEqual(self.a.kind("placed-batch").pieces(), [])
                self.assertEqual(len(read), turn)  # read again: never kept
        self.assertEqual(len(self.a.kind("placed-batch").pieces()), 1)

    def test_a_received_piece_is_kept_once_and_announced_on(self):
        piece = self.a.kind("placed-batch").pieces()[0]
        kind = self.b.kind("placed-batch")
        kind.deliver(piece)
        kind.deliver(piece)
        self.assertEqual(PlacedBatchKind(self.b.gateway).pieces(), [piece])  # after a restart too, the same bytes
        self.assertEqual(PlacedBatchKind(self.b.gateway, depth=-2).pieces(), [])  # past its window: no longer
        self.assertEqual(self.place(self.b, REQUEST_3), self.place(self.a, REQUEST_3))

    def test_delivery_recovers_from_a_write_failure_after_transport_acceptance(self):
        batch = self.b.gateway.gold_settlement.batches
        with mock.patch.object(batch, "keep_placed", side_effect=CoreObservationError("busy")):
            self.travel()
            self.assertIsNone(self.place(self.b, REQUEST_2))
            # The relay offers a refused piece again after a while: a slow computer sees that second refusal here.
            self.assertGreaterEqual(self.b.relay.stats["placed-batch_refused"], 1)
        # No second delivery from A: already seen. C has it even while B is missing it.
        self.assertIsNotNone(self.place(self.c, REQUEST_2))
        self.b.relay.publish_kinds()
        self.assertEqual(self.place(self.b, REQUEST_2), self.place(self.a, REQUEST_2))
        self.b.relay.publish_kinds()
        self.assertEqual(len(batch.placement_page(0, 0, 10, False)), 1)

    def test_retry_rechecks_the_block_and_waits_for_core(self):
        kind = self.b.kind("placed-batch")
        data = self.a.kind("placed-batch").pieces()[0]
        self.assertIs(kind.verify(data), True)
        with mock.patch.object(kind, "_header", return_value=None):
            with self.assertRaises(CoreObservationError):
                kind.deliver(data)
            self.assertEqual(kind.pieces(), [])
        kind.pieces()
        self.assertIsNotNone(self.place(self.b, REQUEST_2))

    def test_retry_restores_an_orphan_only_when_its_branch_returns(self):
        kind = self.b.kind("placed-batch")
        data = self.a.kind("placed-batch").pieces()[0]
        self.assertIs(kind.verify(data), True)
        with mock.patch.object(kind.batches, "keep_placed", side_effect=CoreObservationError("busy")):
            with self.assertRaises(CoreObservationError):
                kind.deliver(data)
        self.headers[self.BLOCK]["confirmations"] = -1
        self.assertEqual(kind.pieces(), [])
        self.assertIsNone(self.place(self.b, REQUEST_2))
        self.headers[self.BLOCK]["confirmations"] = 1
        self.assertEqual(kind.pieces(), [data])
        self.assertEqual(self.place(self.b, REQUEST_2), self.place(self.a, REQUEST_2))

    def test_a_batch_too_large_for_one_piece_is_logged_once(self):
        kind = self.a.kind("placed-batch")
        with mock.patch("relay_gold.MAX_PAYLOAD", 200):
            with self.assertLogs("relay_gold", "WARNING") as logged:
                self.assertEqual(kind.pieces(), [])
                self.assertEqual(kind.pieces(), [])
        self.assertEqual(len(logged.output), 1)
        self.assertIn(self.BLOCK, logged.output[0])
        self.assertIn("3 reports", logged.output[0])

    def test_a_batch_too_large_for_one_piece_travels_as_slices(self):
        # C1 (12 Dec 2026): past about 190 reports a block's batch did not fit one placed-batch piece, so no other
        # node learned where those tickets were and their audits never opened. Here one report per slice.
        with mock.patch.object(PlacedBatchKind, "encode", side_effect=ValueError("too large")), \
                mock.patch("relay_gold.CHUNK_REPORTS", 1):
            self.assertEqual(self.a.kind("placed-batch").pieces(), [])
            chunks = self.a.kind("placed-chunk").pieces()
            self.assertEqual(len(chunks), 3)
            self.travel()
        for node in (self.b, self.c):  # C through B
            for request in (REQUEST, REQUEST_2, REQUEST_3):
                self.assertEqual(self.place(node, request), self.place(self.a, request))
            self.assertEqual(node.relay.stats["placed-chunk_in"], 3)
            self.assertEqual(batch_tables(node), BatchTravelTest.NONE)

    @mock.patch("relay_gold.CHUNK_REPORTS", 2)
    def test_a_slice_is_judged_alone_against_the_block(self):
        kind = self.b.kind("placed-chunk")
        first, second = self.a.kind("placed-chunk").encode_chunks(self.BLOCK, HEAD, self.root, self.reports())
        self.assertIs(kind.verify(second), True)
        kind.deliver(second)  # only the second slice: its own report gets its place, the others not yet
        placed = [request for request in (REQUEST, REQUEST_2, REQUEST_3) if self.place(self.b, request)]
        self.assertEqual(len(placed), 1)
        self.assertEqual(self.place(self.b, placed[0]), self.place(self.a, placed[0]))
        item = json.loads(first)
        self.assertEqual(item["width"], 4)  # three leaves plus padding
        for change in ({"root": "00" * 32}, {"first": 1}, {"width": 5}, {"frontier": ["00" * 32]},
                       {"frontier": item["frontier"] + [None]}, {"frontier": item["frontier"] + [None, "x"]},
                       {"reports": item["reports"][:1]}):
            forged = relay_gold._canonical({**item, **change})
            self.assertIs(kind.verify(forged), False, change)
        self.roots[self.BLOCK] = "77" * 32  # the block commits another root: refused (C never read it before)
        self.assertIs(PlacedChunkKind(self.c.gateway).verify(first), False)
        self.roots[self.BLOCK] = self.root

    def test_orphan_at_first_delivery_can_return_inside_the_window(self):
        with mock.patch.object(self.b.kind("placed-batch"), "_header",
                               return_value={**self.headers[self.BLOCK], "confirmations": -1}):
            self.travel()
            self.assertIsNone(self.place(self.b, REQUEST_2))
            self.assertEqual(self.strikes(self.b, 1), 0)
        self.later(2)
        self.travel()
        self.assertEqual(self.place(self.c, REQUEST_2), self.place(self.a, REQUEST_2))

    @mock.patch("relay_gold.CHUNK_REPORTS", 1)
    @mock.patch.object(PlacedBatchKind, "encode", side_effect=ValueError("too large"))
    def test_both_chunk_sources_rotate_beyond_limit(self, _):
        own = PlacedChunkKind(self.a.gateway, limit=1)
        peer = PlacedChunkKind(self.b.gateway, limit=1)
        expected = own.encode_chunks(self.BLOCK, HEAD, self.root, self.reports())
        sent = [own.pieces()[0] for _ in range(3)]
        self.assertEqual(sent, expected)
        for data in sent:
            self.assertIs(peer.verify(data), True)
            peer.deliver(data)
        self.assertEqual([peer.pieces()[0] for _ in range(4)], expected + expected[:1])

    @mock.patch("relay_gold.CHUNK_REPORTS", 1)
    @mock.patch.object(PlacedBatchKind, "encode", side_effect=ValueError("too large"))
    def test_chunk_write_overflow_uses_transport_without_another_delivery(self, _):
        kind = self.b.kind("placed-chunk")
        kind._retry_cap = 1
        with mock.patch.object(kind.batches, "keep_placed", side_effect=CoreObservationError("busy")):
            self.travel()
        self.assertEqual(self.b.relay.stats["placed-chunk_refused"], 3)
        self.assertEqual((len(kind._retry), len(kind._overflow)), (1, 2))
        for _ in range(3):
            kind.pieces()
        self.assertEqual((len(kind._retry), len(kind._overflow), kind._retry_bytes), (0, 0, 0))
        for request in (REQUEST, REQUEST_2, REQUEST_3):
            self.assertEqual(self.place(self.b, request), self.place(self.a, request))

    @mock.patch("relay_gold.CHUNK_REPORTS", 1)
    def test_trailing_null_is_never_an_extra_frontier_node(self):
        kind = self.b.kind("placed-chunk")
        data = kind.encode_chunks(self.BLOCK, HEAD, self.root, self.reports())[0]
        self.assertIs(kind.verify(data), True)
        item = json.loads(data)
        item["frontier"].append(None)
        self.assertIs(kind.verify(encode_piece(item)), False)

    def test_one_maximal_batch_fits_and_previously_staged_members_survive(self):
        batch = self.b.gateway.gold_settlement.batches
        self.assertGreaterEqual(batch.MAX_REPORT_PLACES, relay_gold.MAX_REPORT_BATCH)
        data = self.a.kind("placed-batch").pieces()[0]
        kind = self.b.kind("placed-batch")
        with mock.patch.object(type(batch), "MAX_REPORT_PLACES", 3):
            kind.deliver(data)
            with closing(sqlite3.connect(batch.database)) as db, db:
                db.execute("DELETE FROM compact_gold_report_places WHERE request_id=?", (REQUEST_3,))
                db.execute("""INSERT INTO compact_gold_report_places SELECT genesis,parent,?,request_id,
                             owner,position,path FROM compact_gold_report_places LIMIT 1""", ("de" * 32,))
            kind.deliver(data)
        for request in (REQUEST, REQUEST_2, REQUEST_3):
            self.assertEqual(self.place(self.b, request), self.place(self.a, request))

    def test_a_thousand_places_arrive_with_their_exact_paths(self):
        batch = self.a.gateway.gold_settlement.batches
        self.a.gateway.head = HEAD
        with closing(sqlite3.connect(batch.database)) as db, db:
            for table in ("compact_gold_batch_members", "compact_gold_batches", "compact_gold_report_places",
                          "compact_gold_reports"):
                db.execute("DELETE FROM " + table)
            db.executemany("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                           ((GENESIS, f"{i:064x}", "b2"*32, f"{i:016x}", 3, PLAN_A, "31"*32,
                             "32"*32, HEAD, "sig") for i in range(1, 1001)))
        req = f"{1:064x}"
        root = batch.prepare({"head_hash": HEAD, "request_id": req})["commitment"]
        with closing(sqlite3.connect(batch.database)) as db, db:
            batch.accept(db, (GENESIS, HEAD, req), root, self.BLOCK, 11)
        self.a.gateway.head = self.BLOCK
        self.roots[self.BLOCK] = root
        self.travel(70)

        def places(node):
            with closing(sqlite3.connect(node.gateway.gold_settlement.database)) as db:
                return db.execute("""SELECT request_id,position,path FROM compact_gold_report_places
                                     ORDER BY request_id""").fetchall()

        source = places(self.a)
        self.assertEqual(len(source), 1000)
        self.assertEqual(source, places(self.b))
        self.assertEqual(source, places(self.c))

    def test_a_batch_that_fits_one_piece_is_not_sliced(self):
        self.assertEqual(self.a.kind("placed-chunk").pieces(), [])
        self.assertEqual(len(self.a.kind("placed-batch").pieces()), 1)

    def test_a_node_without_the_slice_kind_ignores_slices_without_striking(self):
        # Beta 100 and earlier do not carry placed-chunk: STALE, no strike, so mixed versions keep relaying.
        with mock.patch.object(PlacedBatchKind, "encode", side_effect=ValueError("too large")), \
                mock.patch("relay_gold.CHUNK_REPORTS", 1):
            chunk = self.a.kind("placed-chunk").pieces()[0]
        old = self.b.relay
        del old.kinds["placed-chunk"]
        self.assertEqual(old.verify("placed-chunk", chunk), STALE)

    def test_a_batch_whose_reports_left_the_store_is_not_announced(self):
        with closing(sqlite3.connect(self.a.gateway.gold_settlement.database)) as db, db:
            db.execute("DELETE FROM compact_gold_reports WHERE request_id=?", (REQUEST_2,))
        self.assertEqual(self.a.kind("placed-batch").pieces(), [])
        self.assertEqual(PlacedBatchKind(self.a.gateway).pieces(), [])


class ReceiptTravelTest(Line):
    def stage_at_a(self, request=REQUEST):
        entry = receipt_entry(request)
        receipt = receipt_batch([entry])
        self.truth.receipts[receipt] = [(request, entry)]
        self.a.gateway.stage_compact_receipts({"head_hash": HEAD, "receipt": receipt})
        return receipt, entry

    def test_a_receipt_travels_to_the_receipt_queue_of_every_node(self):
        _, entry = self.stage_at_a()
        self.travel()
        for node in (self.a, self.b, self.c):
            self.assertEqual(node.gateway.receipts(), [(REQUEST, entry)])
        self.assertEqual((self.b.relay.stats["receipt_in"], self.c.relay.stats["receipt_in"]), (1, 1))

    def test_a_receipt_from_an_older_block_is_judged_at_the_current_head(self):
        _, entry = self.stage_at_a()
        for node in (self.b, self.c):  # A has not received the new block yet
            node.gateway.head, node.gateway.known = NEW_HEAD, {OLD_HEAD, HEAD, NEW_HEAD}
        self.travel()
        self.assertEqual(self.c.gateway.receipts(), [(REQUEST, entry)])

    def test_a_forged_receipt_stops_at_the_neighbour_with_a_strike(self):
        self.liar(self.a, "receipt")
        self.a.kind("receipt").pieces = lambda: [self.a.kind("receipt").encode(HEAD, "6a" + "00" * 120)]
        self.travel()
        self.assertEqual(self.b.gateway.receipts(), [])
        self.assertEqual((self.stats(self.b)["invalid"], self.strikes(self.b, 1)), (1, 1))
        self.assertEqual((self.c.gateway.receipts(), self.c.relay.stats["receipt_in"]), ([], 0))

    def test_a_settled_receipt_is_stale_without_strike(self):
        receipt, _ = self.stage_at_a()
        self.truth.settled.add(receipt)
        self.liar(self.a, "receipt")  # A has not seen the Gold that settled it yet
        self.travel()
        self.assertEqual(self.b.gateway.receipts(), [])
        self.assertEqual((self.stats(self.b)["stale"], self.stats(self.b)["invalid"]), (1, 0))
        self.assertEqual(self.strikes(self.b, 1), 0)

    def test_a_receipt_from_an_unknown_block_waits(self):
        self.stage_at_a()
        self.a.gateway.head, self.a.gateway.known = NEW_HEAD, {OLD_HEAD, HEAD, NEW_HEAD}
        self.travel()
        self.assertEqual(self.b.gateway.receipts(), [])
        self.assertGreaterEqual(self.stats(self.b)["not_yet"], 1)
        self.assertEqual(self.strikes(self.b, 1), 0)

    def move_all(self, head=NEW_HEAD):
        for node in (self.a, self.b, self.c):
            node.gateway.head, node.gateway.known = head, node.gateway.known | {head}

    def checked(self, node):
        with closing(sqlite3.connect(node.gateway.gold_settlement.database)) as db:
            return db.execute("SELECT request_id,checked_head FROM compact_gold_receipts").fetchall()

    def test_a_receipt_keeps_one_piece_from_block_to_block(self):
        self.stage_at_a()
        self.travel()
        before = [self.stats(node)["received"] for node in (self.a, self.b, self.c)]
        pieces = self.a.kind("receipt").pieces()
        self.assertEqual(len(pieces), 1)
        self.move_all()  # a quiet block: no Gold settles it
        self.travel()
        self.assertEqual([self.stats(node)["received"] for node in (self.a, self.b, self.c)], before)
        self.assertEqual(self.a.kind("receipt").pieces(), pieces)  # the same piece, named by its first block
        for node in (self.a, self.b, self.c):
            self.assertEqual(node.kind("receipt").pieces(), pieces)
            self.assertEqual(self.checked(node), [(REQUEST, NEW_HEAD)])  # checked again at the new head

    def test_a_settled_receipt_is_no_longer_announced(self):
        receipt, _ = self.stage_at_a()
        self.assertEqual(len(self.a.kind("receipt").pieces()), 1)
        self.truth.settled.add(receipt)  # a Gold settled it in the next block
        self.move_all()
        self.assertEqual(self.a.kind("receipt").pieces(), [])
        self.assertEqual(self.a.gateway.receipts(), [])  # retired by the queue itself

    def test_a_receipt_core_cannot_recheck_waits_unannounced(self):
        receipt, entry = self.stage_at_a()
        pieces = self.a.kind("receipt").pieces()
        self.move_all()
        kept = self.truth.receipts.pop(receipt)  # Core busy: cannot say whether it still matters
        self.assertEqual(self.a.kind("receipt").pieces(), [])
        self.assertEqual(self.a.gateway.receipts(), [(REQUEST, entry)])
        self.truth.receipts[receipt] = kept
        self.assertEqual(self.a.kind("receipt").pieces(), pieces)

    def test_receipts_are_rechecked_once_per_head(self):
        self.stage_at_a()
        calls = []
        queue = self.a.gateway.gold_settlement.receipts
        original = queue.settled
        queue.settled = lambda head: calls.append(head) or original(head)
        kind = self.a.kind("receipt")
        for _ in range(3):
            kind.pieces()
        self.move_all()
        for _ in range(3):
            kind.pieces()
        self.assertEqual(calls, [HEAD, NEW_HEAD])

    def test_verdicts(self):
        kind = self.b.kind("receipt")
        receipt = receipt_batch([receipt_entry(REQUEST)])
        self.assertIsNone(kind.verify(kind.encode(HEAD, receipt)))     # Core cannot read it now
        self.truth.receipts[receipt] = [(REQUEST, receipt_entry(REQUEST))]
        self.assertIs(kind.verify(kind.encode(HEAD, receipt)), True)
        self.assertIs(kind.verify(kind.encode(HEAD, "6a00")), False)    # not a receipt envelope
        self.assertIs(kind.verify(kind.encode(HEAD, receipt.upper())), False)
        self.assertIs(kind.verify(kind.encode("00" * 32, receipt)), False)
        self.assertIsNone(kind.verify(kind.encode(NEW_HEAD, receipt)))  # block not received here


class VoteTravelTest(Line):
    def setUp(self):
        super().setUp()
        self.vote = sign(PLAN_A, self.a.payments.round.challenge(PLAN_A))

    def test_a_vote_travels_to_the_payment_round_of_every_node(self):
        self.travel()
        for node in (self.b, self.c):
            self.assertEqual(node.payments.round.votes, {PLAN_A: self.vote})
        self.assertEqual((self.b.relay.stats["vote_in"], self.c.relay.stats["vote_in"]), (1, 1))
        self.assertEqual(self.a.relay.stats["vote_held"], 1)

    def test_a_forged_vote_stops_at_the_neighbour_with_a_strike(self):
        self.b.gateway.work_signer.honest = False  # B's Core says the signature is not PLAN_A's
        self.travel()
        self.assertEqual(self.b.payments.round.votes, {})
        self.assertEqual((self.stats(self.b)["invalid"], self.strikes(self.b, 1)), (1, 1))
        self.assertEqual(self.c.payments.round.votes, {})

    def test_a_vote_on_a_passed_head_is_stale_without_strike(self):
        self.b.gateway.head, self.b.gateway.known = NEW_HEAD, {OLD_HEAD, HEAD, NEW_HEAD}
        self.b.payments.round = self.b.open_round(head=NEW_HEAD)
        self.travel()
        self.assertEqual(self.b.payments.round.votes, {})
        self.assertEqual((self.stats(self.b)["stale"], self.strikes(self.b, 1)), (1, 0))

    def test_a_vote_on_an_unknown_head_waits(self):
        self.a.gateway.head, self.a.gateway.known = NEW_HEAD, {OLD_HEAD, HEAD, NEW_HEAD}
        self.a.payments.round = self.a.open_round(head=NEW_HEAD)
        self.travel()
        self.assertGreaterEqual(self.stats(self.b)["not_yet"], 1)
        self.assertEqual((self.stats(self.b)["invalid"], self.strikes(self.b, 1)), (0, 0))

    def test_verdicts(self):
        kind = self.b.kind("vote")
        self.assertIs(kind.verify(kind.encode(HEAD, PLAN_A, self.vote)), True)
        self.assertIs(kind.verify(kind.encode(HEAD, OUTSIDER, sign(OUTSIDER, "x"))), False)  # not in the plan
        self.assertIs(kind.verify(kind.encode(HEAD, PLAN_B, self.vote)), False)              # not its signature
        self.assertIs(kind.verify(kind.encode(HEAD, PLAN_A, "not base64!")), False)
        self.b.payments.round = None
        self.assertIsNone(kind.verify(kind.encode(HEAD, PLAN_A, self.vote)))   # payment not computed yet
        self.b.payments.round = self.b.open_round(actors=())
        self.assertEqual(kind.verify(kind.encode(HEAD, PLAN_A, self.vote)), STALE)  # no vote taken here
        self.b.payments.round = self.b.open_round()
        kind.deliver(kind.encode(HEAD, PLAN_A, self.vote))
        self.assertEqual(self.b.payments.round.votes, {PLAN_A: self.vote})
        with self.assertRaises(HeadChanged):
            kind.deliver(kind.encode(NEW_HEAD, PLAN_A, self.vote))


if __name__ == "__main__":
    unittest.main(verbosity=2)
