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

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
from audit_payments import AuditPayments, PaymentRound
from gold_audit_proof import receipt_batch
from light_gateway import CoreObservationError, HeadChanged
from native_work_transport import ReplyRouter
from neighbour_relay import NeighbourRelay
from planned_gold_settlement import PlannedGoldSettlement
from planned_work_gateway import PlannedWorkGateway
import relay_gold
from relay_gold import GoldKind, ReceiptKind, VoteKind, add_gold_kinds, decode_piece, encode_piece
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

    def test_three_kinds_and_local_candidates_are_observed(self):
        node = Node(1, {}, Truth(), self.folder)
        self.assertEqual(node.names, ["gold", "receipt", "vote"])
        self.assertEqual(sorted(node.relay.kinds), ["gold", "receipt", "vote"])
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
