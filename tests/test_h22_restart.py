"""Retained public paths survive a cold start. SQLite and the simulated Work relay only."""
from collections import Counter
from contextlib import closing
import sqlite3
import unittest
from unittest.mock import patch

import test_ticket_h22_relay as t
from relay_gold import PLACED_DEPTH


class Restart(unittest.TestCase):
    def setUp(self):
        old = t.Provenance("test_exact_packet_on_normal_relay_after_producer_disappears")
        self.addCleanup(old.doCleanups)
        old.setUp()
        self.root, self.fresh = old.root, old.c
        # The intermediate peer saw the staged candidate and its paths, but
        # no placed packet reached its relay before the process was stopped.
        self.assertEqual(old.b.local_count(), 6)
        self.peer = t.Peer22(old.b.path, tip=t.B)
        self.peer.check_locks = True
        self.network, self.calls = {}, Counter()
        self.node = t.wire(self.peer, self.network, 1)
        self.fork = False
        self.unavailable = False
        for peer in (self.peer, self.fresh):
            self.enterContext(patch.object(peer, "_call", self.chain(peer)))

    def advance(self, height):
        for peer in (self.peer, self.fresh):
            peer.advance(height, self.root)
            if self.fork:
                peer.tip = "ee" * 32
                peer.roots[t.f.FORK] = "11" * 32

    def chain(self, peer):
        read = peer._call

        def observe(method, args):
            if peer is self.peer:
                self.calls[method] += 1
            if method == "getblockheader" and args == [peer.tip] and peer.height > 22:
                parent = (t.f.FORK if self.fork else t.B) if peer.height == 23 else f"{peer.height-1:064x}"
                return dict(hash=peer.tip, height=peer.height, previousblockhash=parent, confirmations=1)
            if method == "getblockheader" and args == [t.B]:
                if self.fork:
                    return dict(hash=t.B,height=22,previousblockhash=t.P,confirmations=-1)
            if method == "getblockheader" and args == [t.f.FORK] and self.fork:
                return dict(hash=t.f.FORK,height=22,previousblockhash=t.P,confirmations=peer.height-21)
            if method == "getblockhash" and args == [22] and self.fork:
                return t.f.FORK
            if method == "getblock" and args[0] == t.B and self.unavailable:
                raise t.f.CoreObservationError("missing H22 body")
            return read(method, args)
        return observe

    def test_new_neighbour_after_h23_restart(self):
        self.advance(23)
        relay = self.node.relay
        relay.publish_kinds()
        print("H23 initial RPC", dict(self.calls))
        published = relay.relay.snapshot()["pieces"]
        self.calls.clear()
        with patch.object(self.peer.batches, "public_candidates", side_effect=AssertionError):
            for _ in range(4):
                relay.publish_kinds()
        self.assertEqual(dict(self.calls),{})
        dest = t.wire(self.fresh,self.network,2)
        self.node.core.links,dest.core.links = [2],[1]
        for _ in range(12):
            self.node.pump()
            dest.pump()
        outcome = (self.peer.local_count(),published,self.fresh.local_count())
        print("retained, offered, received",outcome)
        self.assertEqual(outcome,(6,1,6))
        self.assertEqual((relay.stats["errors"],dest.relay.stats["errors"]),(0,0))
        self.assertFalse(self.peer.batches.has_canonical(t.PUBLIC[0][0],self.peer._head()))

    def test_canonical_reorg_and_return(self):
        relay = self.node.relay
        for fork in (True,False,True,False):
            self.fork = fork
            self.advance(23)
            relay.publish_kinds()
            self.assertEqual(relay.reannounce(["placed-batch"]),int(not fork))
        self.assertEqual(relay.stats["errors"],0)

    def test_failure_does_not_consume_history(self):
        self.advance(23)
        relay = self.node.relay
        self.unavailable = True
        relay.publish_kinds()
        self.assertEqual(relay.reannounce(["placed-batch"]),0)
        self.unavailable = False
        relay.publish_kinds()
        self.assertEqual(relay.reannounce(["placed-batch"]),1)
        self.assertEqual(relay.stats["errors"],0)

    def test_depth_and_expiry(self):
        relay = self.node.relay
        self.advance(22+PLACED_DEPTH)
        relay.publish_kinds()
        self.assertEqual(relay.reannounce(["placed-batch"]),1)
        self.advance(23+PLACED_DEPTH)
        relay.publish_kinds()
        self.assertEqual(relay.reannounce(["placed-batch"]),0)
        self.assertEqual(relay.stats["errors"],0)

    def dense(self):
        # More separate staged parents than active heights: replay the active
        # window instead of reading headers for unrelated stored candidates.
        with closing(sqlite3.connect(self.peer.path)) as db,db:
            db.executemany("INSERT INTO compact_gold_report_places VALUES (?,?,?,?,?,?,?)",
                ((t.G, "fe"+f"{n:062x}","aa"*32,t.PUBLIC[0][0],t.PUBLIC[0][3],0,"[]")
                 for n in range(PLACED_DEPTH+1)))
            plan = db.execute("""EXPLAIN QUERY PLAN SELECT parent FROM compact_gold_report_places
                WHERE genesis=? AND parent>? ORDER BY parent LIMIT 1""",(t.G,"")).fetchall()
            print("parent cursor",plan)

    def test_dense_history_uses_the_most_recent_ancestor_first(self):
        self.dense()
        self.advance(23)
        relay = self.node.relay
        relay.publish_kinds()
        self.assertEqual(relay.reannounce(["placed-batch"]),1)
        self.assertEqual(relay.stats["errors"],0)

    def test_dense_history_stops_and_does_not_read_old_block_bodies(self):
        self.dense()
        at = 2*PLACED_DEPTH
        self.advance(at)
        kind = self.node.kind("placed-batch")

        def history(method,args):
            self.calls[method] += 1
            if method == "getblockhash":
                self.assertGreaterEqual(args[0],at-PLACED_DEPTH)
                return f"{args[0]:064x}"
            if method == "getblockheader":
                height = int(args[0],16)
                self.assertTrue(at-PLACED_DEPTH <= height <= at)
                return dict(hash=args[0],height=height,confirmations=at-height+1,
                            previousblockhash=f"{height-1:064x}")
            raise AssertionError(method)

        with patch.object(self.peer,"_call",history):
            for i in range(PLACED_DEPTH):
                self.assertEqual(kind.pieces(),[])
                self.assertEqual(self.calls["getblockheader"],i+2)
            print("dense startup and completed window",dict(self.calls))
            self.assertEqual(self.calls,Counter(getblockheader=PLACED_DEPTH+1))
            self.calls.clear()
            for _ in range(4):
                self.assertEqual(kind.pieces(),[])
            self.assertEqual(dict(self.calls),{})
