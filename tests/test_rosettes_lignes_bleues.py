"""A blue row of tab 02 (report handed in, audits still to come) shows its rosettes at every node.

23 Dec 2026, Alex: a row showed them only at the node its miner is connected to. The owner hands its near misses over
with the report; the node kept them for itself until a block carried the audit, since Core cannot judge them earlier.
They now travel as soon as they are handed over. A node keeps one only when it opens the report it holds itself, and
nothing is paid from here: each node asks Core once the audit is in a block, as for its own miners' claims.
"""
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
from types import SimpleNamespace
import unittest

import test_ticket_rosette_preview as page  # sets the engine path
import test_relay_reports as mesh
import compact_gold_rosettes as module
from compact_gold_rosettes import CompactGoldRosettes
from relay_reports import EARLY_ROSETTE, EarlyRosetteKind, encode_rosette
from work_relay import STALE

ENTRY, ROOT = page.evidence()


class Store:
    """One node: its database, its claims, and the part of the gateway the relay kind reads."""

    genesis = page.CHAIN

    def __init__(self, folder, name, *, root=ROOT):
        self.path = str(Path(folder) / (name + ".sqlite"))
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("""CREATE TABLE compact_gold_reports (genesis TEXT, request_id TEXT, actor_script TEXT,
                       range_hex TEXT, round INTEGER, count_root TEXT, scientific_root TEXT)""")
        if root is not None:
            self.report(root)
        self.queue = CompactGoldRosettes(self, self.path, clock=lambda: 50000)
        self.gold_settlement = SimpleNamespace(rosettes=self.queue)
        self.kind = EarlyRosetteKind(self)

    def report(self, root):
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?)",
                       (page.CHAIN, page.REQUEST, page.OWNER, "0", 0, page.OTHER, root))

    def hand_over(self, entry=ENTRY):
        """What the owner's node does while Core still refuses the claim."""
        self.queue._too_early(page.HEAD, module.rosette_batch([(module.claim_wire_key(entry), entry)]))

    def early(self):
        with closing(sqlite3.connect(self.path)) as db:
            return [entry for entry, in db.execute("SELECT entry FROM compact_gold_rosette_early")]


class Node:
    pump = mesh.Node.pump

    def __init__(self, store, *, carries=True):
        self.store = store
        self.core = mesh.MeshCore()
        self.router = mesh.ReplyRouter(self.core)
        self.relay = mesh.NeighbourRelay(self.core, self.router, lambda: None)
        if carries:
            self.relay.add_kind(store.kind)


class BlueRows(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = folder.name

    def store(self, name, **options):
        return Store(self.folder, name, **options)

    def line(self, *stores, carries=(True, True, True)):
        nodes = [Node(store, carries=here) for store, here in zip(stores, carries)]
        mesh.link(nodes[0], nodes[1], 1, 2)
        mesh.link(nodes[1], nodes[2], 3, 4)
        return nodes

    def travel(self, nodes):
        for _ in range(12):
            for node in nodes:
                node.relay._next_publish = 0.0  # a sweep a turn, not one every two seconds
                node.pump()

    def test_they_reach_a_node_two_steps_away_before_any_audit(self):
        stores = [self.store(name) for name in "abc"]
        nodes = self.line(*stores)
        stores[0].hand_over()
        self.travel(nodes)
        self.assertEqual([store.early() for store in stores], [[ENTRY]] * 3)
        self.assertEqual(stores[2].queue.waiting(10), [], "Core has not judged them: never in line for a payment")

    def test_the_far_node_shows_them_on_its_own_page(self):
        stores = [self.store(name) for name in "abc"]
        stores[0].hand_over()
        self.travel(self.line(*stores))
        display = page.Display("preview")
        display.setUp()
        self.addCleanup(display.doCleanups)
        display.queue.database = stores[2].path
        display.view["reports"][0].update(source="gateway_pending", scientific_accepted=False)
        display.view["state"]["leases"][0]["source"] = "gateway_pending"
        self.assertEqual(display.preview()["pairs"], [[str(page.START + 11), "1250"]])

    def test_a_claim_that_does_not_open_the_report_is_not_kept_and_nobody_is_struck(self):
        a, b, c = self.store("a"), self.store("b", root="ab" * 32), self.store("c", root="ab" * 32)
        nodes = self.line(a, b, c)
        a.hand_over()
        self.travel(nodes)
        self.assertEqual((b.early(), c.early()), ([], []))
        self.assertEqual(nodes[1].relay.relay.stats["invalid"], 0)

    def test_damaged_bytes_are_never_kept(self):
        b = self.store("b")
        damaged = ENTRY[:-3] + bytes([ENTRY[-3] ^ 1]) + ENTRY[-2:]
        self.assertIsNot(b.kind.verify(encode_rosette(page.CHAIN, damaged)), True)
        self.assertIs(b.kind.verify(b"anything"), False)
        self.assertIs(b.kind.verify(encode_rosette("77" * 32, ENTRY)), False)
        self.assertEqual(b.early(), [])

    def test_a_claim_ahead_of_its_report_waits_for_it(self):
        b = self.store("b", root=None)
        piece = encode_rosette(page.CHAIN, ENTRY)
        self.assertIsNone(b.kind.verify(piece))
        b.report(ROOT)
        self.assertIs(b.kind.verify(piece), True)
        self.assertTrue(b.kind.deliver(piece))
        self.assertFalse(b.kind.deliver(piece), "once")

    def test_an_older_node_in_the_middle_is_left_alone(self):
        stores = [self.store(name) for name in "abc"]
        nodes = self.line(*stores, carries=(True, False, True))
        stores[0].hand_over()
        self.travel(nodes)
        self.assertEqual((stores[1].early(), stores[2].early()), ([], []))
        self.assertEqual(nodes[1].relay.relay.stats["invalid"], 0)

    def test_neighbours_never_take_the_room_of_this_nodes_own_miners(self):
        b = self.store("b")
        limit, module.MAX_EARLY_RELAYED = module.MAX_EARLY_RELAYED, 0
        self.addCleanup(setattr, module, "MAX_EARLY_RELAYED", limit)
        piece = encode_rosette(page.CHAIN, ENTRY)
        self.assertIsNone(b.kind.verify(piece), "asked again later")
        self.assertFalse(b.queue.receive_early(ENTRY))
        b.hand_over()
        self.assertEqual(b.early(), [ENTRY])

    def test_one_already_judged_by_core_does_not_come_back(self):
        b = self.store("b")
        with closing(sqlite3.connect(b.path)) as db, db:
            db.execute("INSERT INTO compact_gold_rosette_claims VALUES (?,?,?)", (page.CHAIN, "99" * 32, ENTRY))
        self.assertIs(b.kind.verify(encode_rosette(page.CHAIN, ENTRY)), STALE)
        self.assertFalse(b.queue.receive_early(ENTRY))
        self.assertEqual(b.early(), [])

    def test_a_restarted_node_tells_them_again_and_the_list_is_read_once(self):
        a = self.store("a")
        a.hand_over()
        fresh = EarlyRosetteKind(a)
        self.assertEqual(fresh.pieces(), [encode_rosette(page.CHAIN, ENTRY)])
        self.assertIs(fresh.pieces(), fresh.pieces())

    def test_every_node_asks_core_once_the_audit_is_in_a_block(self):
        c = self.store("c")
        self.assertTrue(c.queue.receive_early(ENTRY))
        asked = []

        def call(method, params):
            if method == "getblockheader":
                return {"merit_target_q16": 28 * 65536}  # the target of the head: what the page may show
            self.assertEqual(method, "getpgnauditstate")
            return [dict(request_id=key, audited=True) for key in params[3]]
        c._call = call
        c._ready_head = lambda *a: dict(head_hash=page.HEAD)
        c.queue._checked = lambda head, script: asked.append(script) or [
            ("55" * 32, module.claim_wire_key(ENTRY), ENTRY, False)]
        c.queue._ripen(page.HEAD)
        self.assertEqual(len(asked), 1)
        self.assertEqual((c.early(), c.queue.waiting(10)), ([], [ENTRY]))
        self.assertEqual(c.kind.pieces(), [], "the ordinary kind carries it from here")

    def test_the_kind_is_carried_beside_the_ordinary_rosettes(self):
        relay = mesh.NeighbourRelay(mesh.Core(), mesh.ReplyRouter(mesh.Core()), lambda: None)
        gateway = SimpleNamespace(genesis=page.CHAIN, gold_settlement=SimpleNamespace(rosettes=object()))
        mesh.register_report_kinds(relay, gateway)
        self.assertIn(EARLY_ROSETTE, relay.kinds)
        self.assertIn("rosette", relay.kinds)


if __name__ == "__main__":
    unittest.main()
