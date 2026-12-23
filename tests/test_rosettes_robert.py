"""Robert, 17 Dec 2026: the near misses (rosettes) travel with the audited ranges between the nodes, none is lost.

Each miner here is a node with its own store, its own Core view and the real neighbour relay. The chain is a
fixture that keeps the rules of Core: a claim is valid once a block carries the audit of its range
(native_gold_rosette_claims.h), it is paid to the owner of its report, and a block that pays a near miss a
second time is refused (candidate_block_science.cpp).
"""
from collections import Counter, deque
from contextlib import closing
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
from types import SimpleNamespace
import unittest
import unittest.mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]

import compact_gold_rosettes as store
from compact_gold_rosettes import CompactGoldRosettes, claim_position, gold_position
from gold_audit_proof import ROSETTE_TAG, publication_receipt_budget, rosette_batch, rosette_claim
from gold_publication import AUDITED_GOLD_BLOCK, SCIENCE_BLOCK, pushed_payload
from horizon_core_rpc import CoreRpcError
from horizon_gold_proof import compact, push
from horizon_range_awards import gap_identity
from light_gateway import CoreObservationError, HeadChanged
from native_work_transport import ReplyRouter
from neighbour_relay import NeighbourRelay
import relay_reports
from relay_reports import ROSETTE, RosetteKind, decode_rosette, encode_rosette, register_report_kinds
from work_relay import MAX_PIECE, STALE, is_relay_frame

GENESIS = "ab" * 32
ROOM = 400_000
START, WIDTH = 150_000_000_000_000_000_000, 250_000_000_000_000


def integer(value):
    raw = value.to_bytes((value.bit_length() + 7) // 8, "big")
    return compact(len(raw)) + raw


def field(raw):
    return compact(len(raw)) + raw


def certificate(lower, gap, filler=b"\x42" * 60):
    return b"PGN certified gap V2\0" + integer(lower) + integer(gap) + filler


def request_of(number):
    return f"{number:064x}"


class NearMiss:
    """A near miss at permille/1000 of range `number`, with the wire bytes of the real encoder."""

    def __init__(self, owner, number, permille, *, gap=1200, filler=b"\x42" * 60, combined=False):
        self.owner, self.number, self.request = owner, number, request_of(number)
        self.lower, self.length = START + number * WIDTH + permille * (WIDTH // 1000) + 1, gap
        root = "3a" * 32
        evidence = dict(verified=True, network_accepted=False, details_root=root, segment_index=permille // 10,
                        record_index=permille % 10, siblings=["cd" * 32] * 7, segment_bytes="ee" * 90,
                        scientific_bytes=certificate(self.lower, gap, filler).hex())
        if combined:
            from horizon_gold_candidates import combined_scientific_root
            evidence["rosette_opened_roots"] = root, "4b" * 32
            root = combined_scientific_root(root, "4b" * 32)
        self.key, self.entry = rosette_claim(SimpleNamespace(request=self.request, scientific_root=root), evidence)
        self.gap = gap_identity(self.lower, gap)[::-1].hex()


def gold_proof(number, permille, *, membership=True):
    """The native proof of a Gold at this place of the range: both forms of horizon_gold_proof.assemble."""
    lower = START + number * WIDTH + permille * (WIDTH // 1000) + 1
    head = bytes.fromhex(request_of(number))[::-1] + b"\x3a" * 32 + field(b"\x05" * 70)
    branch = compact(2) + b"\xcd" * 64
    if membership:
        payload = (AUDITED_GOLD_BLOCK + head + b"\x3b" * 32 + (3).to_bytes(8, "little") + (1).to_bytes(8, "little")
                   + branch)
    else:
        payload = (SCIENCE_BLOCK + head + field(b"\xee" * 90) + (permille // 10).to_bytes(4, "little") + branch
                   + (permille % 10).to_bytes(8, "little"))
    payload += field(certificate(lower, 1500))
    return (b"\x6a" + push(b"PGNPROOF-UNAPPROVED-1") + push(payload)).hex()


class Chain:
    """What every Core agrees on: the blocks, the audits they carry and the near misses they paid."""

    def __init__(self):
        self.known = {}      # entry -> NearMiss: the proofs that are mathematically true
        self.blocks = [dict(hash="c0" * 32, audits=(), paid=())]

    def tip(self):
        return self.blocks[-1]["hash"]

    def height_of(self, head):
        return next((i for i, b in enumerate(self.blocks) if b["hash"] == head), None)

    def audited(self, height):
        return {r: i for i, b in enumerate(self.blocks[:height + 1]) for r in b["audits"]}

    def paid(self, height):
        return {c.gap: i for i, b in enumerate(self.blocks[:height + 1]) for c in b["paid"]}

    def claims(self, script):
        if script is None:
            return []
        payload = pushed_payload(bytes.fromhex(script), ROSETTE_TAG)
        return [c for e, c in self.known.items() if e in payload]

    def block(self, script=None, audits=()):
        """Append a block with the consensus rules on its rosettes."""
        at = len(self.blocks) - 1
        carried = self.claims(script)
        audited, paid = self.audited(at), self.paid(at)
        for c in carried:
            assert c.request in audited, "Core refuses a claim without its audit"
            assert c.gap not in paid, "Core refuses a near miss already paid"
        self.blocks.append(dict(hash=f"{len(self.blocks):02x}" + os.urandom(31).hex(), audits=tuple(audits),
                                paid=tuple(carried)))
        return carried


class NodeCore:
    """One node's Core: its own height on the chain, and the Work transport to its neighbours."""

    def __init__(self, chain):
        self.chain, self.height = chain, 0
        self.links, self.offers, self.replies = {}, deque(), deque()
        self.checks = 0

    @property
    def tip(self):
        return self.chain.blocks[self.height]["hash"]

    def call(self, method, args):
        if method == "getpgnworkpeers":
            return sorted(self.links)
        if method == "pgnworksend":
            peer, identity, reply, payload = args
            assert is_relay_frame(payload)
            other, back = self.links[peer]
            (other.replies if reply else other.offers).append({"peer": back, "id": identity, "payload": payload})
            return True
        if method == "getblockheader":
            at = self.chain.height_of(args[0])
            return dict(hash=args[0], confirmations=-1 if at is None or at > self.height else self.height - at + 1)
        if method == "getpgnauditstate":
            at = self.chain.audited(self.height).get(args[3][0])
            return [] if at is None else [dict(request_id=args[3][0], audited=True, jobs=[
                dict(slot=slot, state="passed", passed_height=at) for slot in (0, 1)])]
        assert method == "getpgnrosetteclaims", method
        self.checks += 1
        head, script = args
        if head != self.tip:
            raise CoreRpcError(-25, "Rosette claim tip is unavailable")
        payload = pushed_payload(bytes.fromhex(script), ROSETTE_TAG)
        found = sorted(((c, e) for e, c in self.chain.known.items() if e in payload), key=lambda row: row[0].key)
        audited, paid = self.chain.audited(self.height), self.chain.paid(self.height)
        # 26 bytes of domain, the count, then the claims: a claim this chain never found is refused with its batch.
        size = sum(len(entry) for _, entry in found)
        if any(c.request not in audited for c, _ in found) or size != len(payload) - 26 - len(compact(len(found))):
            raise CoreRpcError(-25, "Rosette claim does not match settled audit history")
        return dict(head=head, claims=[dict(gap=c.gap, request=c.request, entry=e.hex(), confirmed=c.gap in paid)
                                       for c, e in found])


class Gateway:
    genesis = GENESIS
    archive_free_gold = False  # the report kind has its own tests (test_relay_reports)

    def __init__(self, core, database):
        self.rpc = core
        self.gold_settlement = SimpleNamespace(rosettes=CompactGoldRosettes(self, database))

    def _head(self):
        return dict(genesis=GENESIS, head_hash=self.rpc.tip, head_height=self.rpc.height, ready=True)

    def _ready_head(self, expected, operation):
        head = self._head()
        if expected not in (None, head["head_hash"]):
            raise HeadChanged(operation)
        return head

    def _call(self, method, args=None):
        return self.rpc.call(method, args)


class Node:
    def __init__(self, chain, database):
        self.core, self.database = NodeCore(chain), database
        self.core.height = len(chain.blocks) - 1
        self.now = 0.0
        self.start()

    def start(self):
        """Also a restart: everything in memory is new, only the database stays."""
        self.gateway = Gateway(self.core, self.database)
        self.queue = self.gateway.gold_settlement.rosettes
        self.router = ReplyRouter(self.core)
        self.relay = NeighbourRelay(self.core, self.router, lambda: None, relay_options=dict(clock=lambda: self.now))
        self.kind = register_report_kinds(self.relay, self.gateway)[0]
        self.kind.clock = lambda: self.now

    def stage(self, *claims):
        self.queue.stage({"head_hash": self.core.tip, "claims": rosette_batch((c.key, c.entry) for c in claims)})

    def held(self):
        return {entry for entry in self.queue.waiting(10_000)}

    def pump(self):
        while self.core.offers:
            message = self.core.offers.popleft()
            answer = self.relay.offer(message["peer"], message["id"], message["payload"])
            self.core.call("pgnworksend", [message["peer"], message["id"], True, answer])
        while self.core.replies:
            self.router.route(self.core.replies.popleft())
        self.relay._next_publish = 0.0
        self.relay.step(wait=0)


class Net(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder, self.chain, self.nodes = Path(folder.name), Chain(), []

    def node(self):
        node = Node(self.chain, str(self.folder / f"{len(self.nodes)}.sqlite"))
        self.nodes.append(node)
        return node

    def line(self, count=3):
        nodes = [self.node() for _ in range(count)]
        for a, b in zip(nodes, nodes[1:]):
            self.link(a, b)
        return nodes

    def link(self, a, b):
        ia, ib = self.nodes.index(a) + 1, self.nodes.index(b) + 1
        a.core.links[ib], b.core.links[ia] = (b.core, ia), (a.core, ib)

    def unlink(self, node):
        me = self.nodes.index(node) + 1
        node.core.links.clear()
        for other in self.nodes:
            other.core.links.pop(me, None)

    def find(self, owner, number, *places, **options):
        found = [NearMiss(owner, number, place, **options) for place in places]
        self.chain.known.update((c.entry, c) for c in found)
        return found

    def travel(self, turns=12, seconds=1.0, nodes=None):
        for _ in range(turns):
            for node in nodes or self.nodes:
                node.now += seconds
                node.pump()

    def sync(self, *nodes):
        for node in nodes or self.nodes:
            node.core.height = len(self.chain.blocks) - 1

    def gold(self, winner, *, room=ROOM, gold=None, audits=()):
        """One Gold block of this miner, accepted by the chain, known to every node."""
        carried = self.chain.block(winner.queue.for_block(winner.core.tip, room, gold=gold), audits)
        self.sync()
        return carried


def same(claims):
    return {c.entry for c in claims}


class ThreeMiners(Net):
    def test_the_gold_of_one_carries_the_rosettes_of_the_two_others(self):
        a, b, c = self.line()
        of_a = self.find("A", 1, 100, 500, 900) + self.find("A", 2, 50)
        of_b, of_c = self.find("B", 3, 700), self.find("C", 4, 10, 20, combined=True)
        self.chain.block(audits=[request_of(n) for n in (1, 2, 3, 4)])
        self.sync()
        a.stage(*of_a), b.stage(*of_b), c.stage(*of_c)
        self.travel()
        everything = same(of_a + of_b + of_c)
        for node in (a, b, c):  # A and C are not neighbours: B passed theirs on
            self.assertEqual(node.held(), everything)
        self.assertEqual([node.relay.stats["rosette_in"] for node in (a, b, c)], [3, 6, 5])
        carried = self.gold(c)
        self.assertEqual(same(carried), everything)
        self.assertEqual(Counter(x.owner for x in carried), dict(A=4, B=1, C=2))  # paid to their finders

    def test_no_rosette_is_paid_twice(self):
        a, b, c = self.line()
        first = self.find("A", 1, 100, 500)
        self.chain.block(audits=[request_of(1), request_of(2)])
        self.sync()
        a.stage(*first)
        self.travel()
        self.assertEqual(same(self.gold(b)), same(first))
        # At once, before any sweep: the chain fixture asserts that no block pays one of them again.
        self.assertEqual([self.gold(node) for node in (a, b, c)], [[], [], []])
        late = self.find("C", 2, 300)
        c.stage(*late)
        a.stage(*first)  # the settlement of A's ticket offers the same proofs once more
        self.travel()
        self.assertEqual(same(self.gold(a)), same(late))
        self.assertEqual(max(Counter(x.gap for block in self.chain.blocks for x in block["paid"]).values()), 1)

    def test_two_golds_at_the_same_height_pay_once(self):
        a, b = self.line(2)
        found = self.find("A", 1, 100)
        self.chain.block(audits=[request_of(1)])
        self.sync()
        a.stage(*found)
        self.travel()
        rival = b.queue.for_block(b.core.tip, ROOM)
        self.assertEqual(same(self.gold(a)), same(found))
        with self.assertRaisesRegex(AssertionError, "already paid"):
            self.chain.block(rival)  # the losing block would be refused; its miner builds again
        self.assertIsNone(b.queue.for_block(b.core.tip, ROOM))

    def test_a_node_that_never_finds_a_gold_drops_what_is_paid(self):
        a, b = self.line(2)
        found = self.find("A", 1, *range(0, 1000, 10))
        self.chain.block(audits=[request_of(1)])
        self.sync()
        a.stage(*found)
        self.travel()
        self.assertEqual(len(b.held()), 100)
        self.assertEqual(len(self.gold(a)), 100)
        self.travel()
        self.assertEqual((b.held(), b.kind.pieces()), (set(), []))
        checks = b.core.checks
        self.travel()
        self.assertEqual(b.core.checks, checks, "an unchanged head costs nothing more")

    def late_neighbour(self):
        """B hears of A's near misses one head behind their audit's block, and reaches the block that pays them at
        once (bench zero-doublon42, 20 Dec 2026: 77 of the 87 claims of node A were paid, each asked again per head)."""
        a, b = self.line(2)
        found = self.find("A", 1, 100, 200, 300)
        self.chain.block(audits=[request_of(1)])
        a.core.height = 1
        a.stage(*found)
        self.travel(6)
        self.assertEqual((a.held(), b.held()), (same(found), set()))
        self.assertEqual(same(self.gold(a)), same(found))
        self.travel(3)
        return a, b, found

    def test_a_claim_already_paid_is_asked_of_core_once(self):
        a, b, found = self.late_neighbour()
        before = b.core.checks
        for _ in range(5):
            self.chain.block()
            self.sync()
            self.travel(2)
        self.assertEqual(b.core.checks - before, 0, "Core redoes a whole proof per question")
        self.assertEqual((b.held(), b.queue.for_block(b.core.tip, ROOM)), (set(), None))

    def test_a_claim_learned_paid_comes_back_when_a_reorganisation_unpays_it(self):
        a, b, found = self.late_neighbour()
        self.chain.blocks.pop()
        self.chain.block(), self.chain.block()
        self.sync()
        self.travel()
        self.assertEqual(b.held(), same(found))
        self.assertEqual(same(self.gold(b)), same(found))

    def test_a_full_block_leaves_the_newest_for_the_next_gold(self):
        a, b = self.line(2)
        old, new = self.find("A", 1, 800, 900), self.find("B", 2, 100, 200)
        self.chain.block(audits=[request_of(1), request_of(2)])
        self.sync()
        a.stage(*old)
        self.travel()
        b.stage(*new)
        self.travel()
        room = 3 * len(old[0].entry) + 80
        first = self.gold(b, room=room)
        self.assertEqual(len(first), 3)
        self.assertLessEqual(same(old), same(first))
        # The place freed by the paid ones is used at once, even when they are still first in A's line.
        second = self.gold(a, room=2 * len(old[0].entry) + 80)
        self.assertEqual(same(first + second), same(old + new))


class Restart(Net):
    def test_nothing_is_lost_when_every_node_restarts_and_the_finder_leaves(self):
        a, b, c = self.line()
        found = self.find("A", 1, 100, 200, 300)
        self.chain.block(audits=[request_of(1)])
        self.sync()
        a.stage(*found)
        a.start()  # before its first announcement
        self.travel()
        self.unlink(a)
        b.start(), c.start()
        self.travel(nodes=[b, c])
        self.assertEqual(b.held(), same(found))
        self.assertEqual({x.owner for x in self.gold(c)}, {"A"})
        self.assertEqual(self.chain.paid(99).keys(), {x.gap for x in found})

    def test_a_neighbour_connected_later_receives_what_waits(self):
        a, b = self.node(), self.node()
        found = self.find("A", 1, 100, 200)
        self.chain.block(audits=[request_of(1)])
        self.sync()
        a.stage(*found)
        self.travel()
        self.assertEqual(b.held(), set())
        self.link(a, b)
        self.travel()
        self.assertEqual(b.held(), same(found))

    def test_a_payment_undone_by_a_reorganisation_is_made_again(self):
        a, b = self.line(2)
        found = self.find("A", 1, 100, 200)
        self.chain.block(audits=[request_of(1)])
        self.sync()
        a.stage(*found)
        self.travel()
        self.gold(b)
        self.travel()
        self.assertEqual((a.held(), b.held()), (set(), set()))
        self.chain.blocks.pop()           # the paying block leaves the branch
        self.chain.block(), self.chain.block()
        self.sync()
        self.travel()
        self.assertEqual((a.held(), b.held()), (same(found), same(found)))
        self.assertEqual(same(self.gold(a)), same(found))

    def test_the_tables_of_an_older_version_are_kept(self):
        path = str(self.folder / "old.sqlite")
        found, = self.find("A", 1, 100)
        with closing(sqlite3.connect(path)) as db, db:
            db.execute("""CREATE TABLE compact_gold_rosette_claims (genesis TEXT NOT NULL, gap TEXT NOT NULL,
                          entry BLOB NOT NULL, PRIMARY KEY(genesis,gap))""")
            db.execute("INSERT INTO compact_gold_rosette_claims VALUES (?,?,?)", (GENESIS, found.gap, found.entry))
        self.chain.block(audits=[request_of(1)])
        self.assertEqual(Node(self.chain, path).held(), {found.entry})


class SeveralGoldsInOneRange(Net):
    def test_each_gold_carries_the_near_misses_before_its_place(self):
        a, b = self.line(2)
        # Range 1 of A: Golds at 200, 500 and 800. Near misses all along it, and one in B's range 2.
        before, between, third, after = (self.find("A", 1, *places)[0:] for places in
                                         ((50, 199), (201, 499), (501,), (801, 950)))
        other = self.find("B", 2, 990)
        self.chain.block(audits=[request_of(2)])
        self.sync()
        b.stage(*other)
        self.travel()
        # First Gold: its own range is audited only afterwards, so it carries the other ranges.
        self.assertEqual(same(self.gold(a, audits=[request_of(1)])), same(other))
        a.stage(*before, *between, *third, *after)
        self.travel()
        second = self.gold(a, gold=(request_of(1), gold_proof(1, 500)))
        self.assertEqual(same(second), same(before + between))
        last = self.gold(a, gold=(request_of(1), gold_proof(1, 800, membership=False)))
        self.assertEqual(same(last), same(third))
        self.travel()
        # What follows the last Gold of the range waits for the next Gold, here another miner's.
        self.assertEqual(same(self.gold(b)), same(after))

    def test_a_gap_that_is_the_gold_of_this_block_is_not_carried_as_a_rosette(self):
        """The target rose, the gap waits as a rosette; it falls back, and the gap wins a block as a Gold."""
        a, _ = self.line(2)
        found = self.find("A", 1, 100, 400)
        self.chain.block(audits=[request_of(1)])
        self.sync()
        a.stage(*found)
        self.travel()
        carried = self.gold(a, gold=(request_of(1), gold_proof(1, 400)))
        self.assertEqual(Counter(c.entry for c in carried), Counter(same(found[:1])))

    def test_the_rosette_of_another_miner_never_rides_with_the_gold_of_the_same_gap(self):
        """Two reports of one range: Core would refuse the whole block of the second miner (Fable, 22 Dec 2026)."""
        a, b = self.line(2)
        found = self.find("A", 1, 100, 400)
        self.chain.block(audits=[request_of(1)])
        self.sync()
        a.stage(*found)
        self.travel()
        mine, other = (bytes.fromhex(request_of(n))[::-1] for n in (1, 9))
        proof = gold_proof(1, 400).replace(mine.hex(), other.hex())
        self.assertEqual(gold_position(proof)[0], other)
        carried = self.gold(b, gold=(request_of(9), proof))
        self.assertEqual(Counter(c.entry for c in carried), Counter(same(found[:1])))

    def test_the_gold_of_another_range_is_not_held_back(self):
        a, b = self.line(2)
        found = self.find("A", 1, 900)
        self.chain.block(audits=[request_of(1), request_of(2)])
        self.sync()
        a.stage(*found)
        self.travel()
        self.assertEqual(same(self.gold(b, gold=(request_of(2), gold_proof(2, 5)))), same(found))

    def test_an_unreadable_place_holds_back_only_its_own_range(self):
        a = self.node()
        own, other = self.find("A", 1, 10), self.find("B", 2, 10)
        self.chain.block(audits=[request_of(1), request_of(2)])
        self.sync()
        a.stage(*own, *other)
        for proof in ("", "6a", gold_proof(1, 500)[:-2], gold_proof(2, 500)):
            script = a.queue.for_block(a.core.tip, ROOM, gold=(request_of(1), proof))
            self.assertEqual(same(self.chain.claims(script)), same(other))

    def test_a_gold_without_rosettes_says_why_in_the_journal(self):
        a = self.node()
        with self.assertLogs(level="WARNING") as journal:
            self.assertIsNone(a.queue.for_block(a.core.tip, ROOM))
        self.assertIn("(none to carry): 0 waiting here, 0 of its own range after its place", journal.output[0])
        later = self.find("A", 1, 900)
        self.chain.block(audits=[request_of(1)])
        self.sync()
        a.stage(*later)
        with self.assertLogs(level="WARNING") as journal:
            self.assertIsNone(a.queue.for_block(a.core.tip, ROOM, gold=(request_of(1), gold_proof(1, 500))))
        self.assertIn(f"(none to carry): {len(later)} waiting here, {len(later)} of its own range after its place",
                      journal.output[0])
        with self.assertLogs(level="WARNING") as journal:
            self.assertIsNone(a.queue.for_block(a.core.tip, 0))
        self.assertIn("(no room left)", journal.output[0])
        self.assertEqual(same(self.chain.claims(a.queue.for_block(a.core.tip, ROOM))), same(later), "nothing changed")

    def test_the_place_is_read_like_segment_and_record_index(self):
        found = [NearMiss("A", 7, place, combined=place % 2 == 1) for place in (3, 9, 10, 11, 487, 999)]
        self.assertEqual([claim_position(c.entry) for c in found], [(c.key[0], c.lower) for c in found])
        self.assertEqual(sorted(found, key=lambda c: c.key[1:]), sorted(found, key=lambda c: c.lower))
        for membership in (True, False):
            self.assertEqual(gold_position(gold_proof(7, 487, membership=membership)), (found[4].key[0], found[4].lower))


class ManyNearMisses(Net):
    """Alex, 18 Dec 2026: a ticket with 10, 120 or 130 near misses, and 2, 3 or 5 Golds in one range.

    The claims have the real size (about 4 000 bytes; 3 829 to 4 255 in the lab bench of 17 Dec) and each Gold the
    room of a further Gold, publication_receipt_budget: about a hundred fit in one block. The rest waits at the
    nodes for the next Gold. None is lost, and none is paid twice: the Chain fixture refuses that, like Core."""
    FILLER = b"\x42" * 3_500

    def room(self):
        # A block already almost full of reports (Beta 144: 2 MB): the room every block had until then.
        return min(460_000, publication_receipt_budget(gold_proof(1, 500), ""))

    def per_block(self, found):
        size = len(found[0].entry)
        self.assertTrue(all(len(c.entry) == size for c in found) and 3_800 < size < 4_300, size)
        return (self.room() - 80) // size  # for_block keeps 80 bytes for the batch header

    def until_empty(self, winner):
        blocks = []
        for _ in range(5):
            carried = self.gold(winner, room=self.room())
            if not carried:
                return blocks
            blocks.append(carried)
            self.travel()
        self.fail("the near misses never ran out")

    def test_a_ticket_without_gold_with_10_120_or_130_near_misses(self):
        a, b = self.line(2)
        for number, count in enumerate((10, 120, 130), start=1):
            with self.subTest(near_misses=count):
                found = self.find("A", number, *range(count), filler=self.FILLER)
                per = self.per_block(found)
                self.assertLess(per, 120)
                self.chain.block(audits=[request_of(number)])  # the ticket is audited, no Gold
                self.sync()
                a.stage(*found)
                self.travel()
                # Another miner's Golds carry them, as many as fit in each block, the oldest first.
                blocks = self.until_empty(b)
                full, rest = divmod(count, per)
                self.assertEqual([len(carried) for carried in blocks], [per] * full + [rest] * (rest > 0))
                self.assertEqual(Counter(c.entry for carried in blocks for c in carried), Counter(same(found)))

    def test_two_three_or_five_golds_in_a_range_with_130_near_misses(self):
        a, b = self.line(2)
        for number, golds in ((1, 2), (2, 3), (3, 5)):
            with self.subTest(golds=golds):
                places = [(i + 1) * 1000 // (golds + 1) for i in range(golds)]
                found = self.find("A", number, *[p for p in range(0, 1000, 7) if p not in places][:130],
                                  filler=self.FILLER)
                per = self.per_block(found)
                # First Gold: its own range is audited only by this block, so it carries nothing of it.
                self.assertEqual(self.gold(a, room=self.room(), audits=[request_of(number)]), [])
                a.stage(*found)
                self.travel()
                carried = {}
                for place in places[1:]:
                    block = self.gold(a, room=self.room(), gold=(request_of(number), gold_proof(number, place)))
                    self.assertLessEqual(len(block), per)
                    self.assertTrue(all(c.lower <= START + number * WIDTH + place * (WIDTH // 1000) for c in block))
                    carried[place] = block
                    self.travel()
                # After the last Gold of the range, the next Gold of any miner carries the rest.
                after = self.until_empty(b)
                self.assertTrue(after and all(len(block) <= per for block in after))
                paid = [c for block in (*carried.values(), *after) for c in block]
                self.assertEqual(Counter(c.entry for c in paid), Counter(same(found)))


class InvalidRelay(Net):
    def setUp(self):
        super().setUp()
        self.a, self.b, self.c = self.line()
        self.good, = self.find("A", 1, 100)
        self.forged = NearMiss("A", 1, 300)  # never added to the proofs that are true

    def push(self, piece):
        """A hostile neighbour A sends a piece its own Core would refuse."""
        self.a.relay.verify = self.a.relay.relay.verify = lambda kind, data: True
        self.a.relay.relay.publish(ROSETTE, piece)
        self.travel()

    def strikes(self):
        return len(self.b.relay.relay._peers[1].strikes)

    def test_malformed_or_foreign_pieces_stop_at_the_first_neighbour(self):
        self.chain.block(audits=[request_of(1)])
        self.sync()
        good = encode_rosette(GENESIS, self.good.entry)
        bad = [b"PGN/RELAY-ROSETTE/1\0", good[:-1], good + b"\0", b"x" + good, encode_rosette("cd" * 32, self.good.entry),
               encode_rosette(GENESIS, self.good.entry + self.good.entry)]
        for number, piece in enumerate(bad, 1):
            with self.subTest(piece=number):
                self.assertIs(self.b.kind.verify(piece), False)
                self.push(piece)
                self.assertEqual((self.b.held(), self.c.held(), self.strikes()), (set(), set(), number))
        self.assertEqual(self.b.core.checks, 0)
        with self.assertRaises(ValueError):
            decode_rosette(good + b"\0" * MAX_PIECE)

    def test_a_forged_claim_never_enters_and_strikes_once_its_audit_is_buried(self):
        self.chain.block(audits=[request_of(1)])
        self.sync()
        piece = encode_rosette(GENESIS, self.forged.entry)
        self.push(piece)
        self.assertEqual((self.b.held(), self.c.held(), self.strikes()), (set(), set(), 0))
        self.assertEqual(self.b.core.checks, 1, "one verification per head, whatever the retries")
        for _ in range(relay_reports.SETTLE_DEPTH):
            self.chain.block()
        self.sync()
        self.assertIs(self.b.kind.verify(piece), False)
        self.travel(seconds=5)
        self.assertEqual((self.strikes(), self.b.held()), (1, set()))

    def test_a_claim_that_comes_before_its_audit_block_is_accepted_after_it(self):
        self.chain.block(audits=[request_of(1)])
        self.sync(self.a)
        self.a.stage(self.good)
        self.travel(turns=40, seconds=5)  # longer than the relay keeps a piece it cannot judge
        self.assertEqual((self.b.held(), self.strikes()), (set(), 0))
        self.chain.block()
        self.sync()
        self.travel()
        self.assertEqual((self.b.held(), self.c.held()), ({self.good.entry}, {self.good.entry}))

    def test_a_second_proof_of_the_same_near_miss_is_not_relayed(self):
        twin, = self.find("A", 1, 100, filler=b"\x43" * 60)
        self.assertEqual((twin.gap, twin.key), (self.good.gap, self.good.key))
        self.chain.block(audits=[request_of(1)])
        self.sync()
        self.b.stage(self.good)
        self.assertEqual(self.b.kind.verify(encode_rosette(GENESIS, twin.entry)), STALE)
        self.assertEqual(self.b.core.checks, 1)
        self.push(encode_rosette(GENESIS, twin.entry))
        self.assertEqual((self.b.held(), self.c.held(), self.strikes()), ({self.good.entry}, {self.good.entry}, 0))

    def test_verifications_and_store_are_bounded_and_the_rest_waits(self):
        many = self.find("A", 2, *range(20))
        self.chain.block(audits=[request_of(2)])
        self.sync()
        pieces = [encode_rosette(GENESIS, c.entry) for c in many]
        self.enterContext(unittest.mock.patch.object(relay_reports, "ROSETTE_CHECKS", 5))
        self.assertEqual([self.b.kind.verify(piece) for piece in pieces], [True] * 5 + [None] * 15)
        self.b.now += 61
        self.assertIs(self.b.kind.verify(pieces[5]), True)
        self.enterContext(unittest.mock.patch.object(store, "MAX_WAITING", 1))
        self.b.kind.deliver(pieces[5])
        self.assertIsNone(self.b.kind.verify(pieces[6]))
        self.b.stage(many[7])  # this node's own near miss always enters
        self.assertEqual(self.b.held(), {many[5].entry, many[7].entry})

    def test_a_new_near_miss_behind_a_long_line_reaches_the_neighbours(self):
        """Testnet, 22 Dec 2026: 3,801 near misses waited at one node, which only told of its 1,024 oldest."""
        many = self.find("A", 2, *range(12))
        self.chain.block(audits=[request_of(2)])
        self.sync()
        self.enterContext(unittest.mock.patch.object(relay_reports, "HELD_ROSETTES", 4))
        for claim in many:
            self.a.stage(claim)
        self.assertEqual(self.a.queue.waiting(4), [many[i].entry for i in (0, 1, 10, 11)], "the oldest and the newest")
        self.assertEqual(self.a.queue.waiting(12), [claim.entry for claim in many], "all of them, once each")
        self.assertEqual(self.a.queue.waiting(11), [claim.entry for claim in many[:10] + many[11:]])
        size = sum(len(claim.entry) for claim in many)
        with unittest.mock.patch.object(store, "_ANNOUNCED_BYTES", size // 3):
            told = self.a.queue.waiting(12)
            self.assertLessEqual(sum(map(len, told)), size // 3)
            self.assertEqual((told[0], told[-1]), (many[0].entry, many[-1].entry))
        self.travel()
        self.assertIn(many[-1].entry, self.b.held())
        self.assertIn(many[0].entry, self.c.held())

    def test_each_rosette_is_sent_once_to_each_neighbour(self):
        self.chain.block(audits=[request_of(1)])
        self.sync()
        self.a.stage(self.good)
        for _ in range(5):
            self.travel(seconds=20)
            self.chain.block()
            self.sync()
        self.assertEqual([node.relay.stats["rosette_in"] for node in self.nodes], [0, 1, 1])
        self.assertEqual([node.relay.relay.stats["data_pieces"] for node in self.nodes], [1, 1, 0])


class Publication(unittest.TestCase):
    """The further Gold of a range, through the real PlannedGoldSettlement.submit."""

    def submit(self, rosettes, *, refuse=False):
        import test_gold_production_cycle as m
        case = m.ProductionCycle()
        self.addCleanup(case.doCleanups)
        case.setUp()
        case.expire()
        case.produce(1478)
        settlement, gateway = case.f.settlement, case.f.g
        request, root, proof = request_of(9), "3a" * 32, gold_proof(9, 500)
        with closing(sqlite3.connect(settlement.database)) as db, db:
            db.execute("INSERT INTO genesis_gold_publications (genesis,request_id,parent,root) VALUES (?,?,?,?)",
                       (gateway.genesis, request, gateway.tip, root))
        templates, original = [], gateway._call

        def call(method, args):
            if method != "getpgnscientifictemplate":
                return original(method, args)
            templates.append(args)
            if refuse and len(args) > 9 and args[9] is not None:
                raise CoreObservationError("rosettes refused")
            raise KeyboardInterrupt  # the template is built: the rest is unchanged
        gateway._call = call
        settlement.rosettes = rosettes
        with self.assertRaises(KeyboardInterrupt):
            settlement.submit(dict(head_hash=gateway.tip, request_id=request, commitment=root, proof=proof,
                                   header_time=1_800_000_000))
        return request, proof, gateway.tip, templates

    def test_a_further_gold_gives_its_place_and_carries_the_claims(self):
        asked = []
        rosettes = SimpleNamespace(for_block=lambda *args, **options: asked.append((args, options)) or "6a51")
        request, proof, tip, (template,) = self.submit(rosettes)
        ((head, room), options), = asked
        self.assertEqual((head, options), (tip, dict(gold=(request, proof))))
        self.assertTrue(1_900_000 < room < 2_000_000)  # for_block keeps to one proof, 1 MB
        self.assertEqual((template[0], template[1:9], template[9], template[12]), (proof, [None] * 8, "6a51", 1_800_000_000))

    def test_refused_rosettes_never_cost_the_gold(self):
        rosettes = SimpleNamespace(for_block=lambda *args, **options: "6a51")
        *_, templates = self.submit(rosettes, refuse=True)
        self.assertEqual([t[9] for t in templates], ["6a51", None])

    def test_an_unavailable_queue_never_costs_the_gold(self):
        def down(*args, **options):
            raise CoreObservationError("busy")
        *_, (template,) = self.submit(SimpleNamespace(for_block=down))
        self.assertEqual((template[1:12], template[12]), ([None] * 11, 1_800_000_000))


if __name__ == "__main__":
    unittest.main(verbosity=2)
