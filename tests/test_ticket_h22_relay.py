"""Six synthetic commitments, real batch relay and SQLite. No active node."""
from pathlib import Path
import sqlite3
import tempfile
from unittest.mock import patch
import test_relay_gold as mesh
import unittest
from contextlib import closing

import test_ticket60_coverage as f
from relay_gold import BatchKind, PlacedBatchKind, PlacedChunkKind, STALE

G, P, B = f.f.CHAIN, f.PARENT, f.CHILD
# The six public ticket numbers at H22, using synthetic owners and digests.
IDS = [27, 71, 76, 51, 92, 102]
PUBLIC = [(f.f.lane_request(G, G, i-1), f'{i-1:016x}', 0,
           '0014'+f'{i:040x}', f'{i+123:064x}', f'{i+456:064x}', 'synthetic') for i in IDS]


class Peer22(f.Peer):
    height = 21

    def _head(self):
        return dict(ready=True, genesis=G, head_height=self.height, head_hash=self.tip)

    def advance(self, height, root):
        self.height, self.tip = height, B if height == 22 else f'{height:064x}'
        self.roots[B] = root

    def _call(self, method, args):
        if getattr(self,'check_locks',False):
            with closing(sqlite3.connect(self.path,timeout=0)) as db:
                db.execute("BEGIN EXCLUSIVE")
                db.rollback()
        if method == 'getblockheader':
            block, = args
            h = {B:22, P:21}.get(block, self.height)
            return dict(hash=block, height=h, confirmations=-1 if self.tip == f.FORK and block == B else self.height-h+1,
                        previousblockhash=P if h == 22 else '88'*32)
        if method == 'getblockhash':
            assert args == [22] or args == [self.height]
            return self.tip if args == [self.height] else B
        return super()._call(method, args)

    @property
    def batches(self):
        return self.gold_settlement.batches

    def staged(self, rows=PUBLIC):
        # Same already-staged report representation as tests/test_relay_gold.py:71
        with closing(sqlite3.connect(self.path)) as db, db:
            db.executemany('INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)',
                           ((G,k,G,n,r,a,c,s,P,sig) for k,n,r,a,c,s,sig in rows))

    def local_count(self):
        return sum(self.batches.report_place(k,a,self.height,f.f.GoldReport(G,k,int(n,16),r,a,c,s),
                                             strict=True) is not None
                   for k,n,r,a,c,s,_ in PUBLIC)



def wire(peer, network, ident):
    # Reuse the production registration, exercising only the relevant kinds.
    peer.planned_gold_work = lambda payload: None
    node = mesh.Node.__new__(mesh.Node)
    node.core = network[ident] = mesh.MeshCore(ident,network)
    node.router = mesh.ReplyRouter(node.core)
    node.relay = mesh.NeighbourRelay(node.core,node.router,lambda: None)
    mesh.add_gold_kinds(node.relay,peer)
    for name in list(node.relay.kinds):
        if name not in ("batch","placed-batch","placed-chunk"):
            del node.relay.kinds[name]
    return node


class Provenance(unittest.TestCase):
    def setUp(self):
        path = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.a, self.b, self.c = (Peer22(path/f"{n}.sqlite",tip=P) for n in range(3))
        self.winner = PUBLIC[-1][0]
        self.a.staged()
        self.root = self.a.batches.prepare(dict(head_hash=P,request_id=self.winner))["commitment"]
        packet, = BatchKind(self.a).pieces()
        batch = BatchKind(self.b)
        self.assertIsNone(batch.verify(packet))
        self.b.staged()
        self.assertIs(batch.verify(packet),True)
        batch.deliver(packet)
        self.assertEqual(batch.pieces(),[packet])
        for peer in (self.a,self.b,self.c):
            peer.advance(22,self.root)
            peer.check_locks = True
        self.assertIs(batch.verify(packet),STALE)
        self.assertEqual(batch.pieces(),[])
        self.assertFalse(self.b.batches.relayed(P))

    def test_exact_packet_on_normal_relay_after_producer_disappears(self):
        self.assertEqual([p.local_count() for p in (self.a,self.b,self.c)],[6,6,0])
        network = {}
        node, dest = wire(self.b,network,1), wire(self.c,network,2)
        node.core.links, dest.core.links = [2],[1]
        for _ in range(12):
            node.pump()
            dest.pump()
        self.assertEqual(node.relay.stats["errors"],0)
        self.assertEqual(dest.relay.stats["errors"],0)
        self.assertEqual(self.c.local_count(),6)
        self.c.tip = f.FORK
        self.c.roots[f.FORK] = '77'*32
        dest.relay.publish_kinds()
        self.assertEqual(dest.relay.reannounce(["placed-batch"]),0)
        self.c.tip = B
        dest.relay.publish_kinds()
        self.assertEqual(dest.relay.reannounce(["placed-batch"]),1)
        with closing(sqlite3.connect(self.a.path)) as db,db:
            self.a.batches.accept(db,(G,P,self.winner),self.root,B,22)
        normal, = self.a.relay.pieces()
        self.assertEqual(self.c.relay.pieces(),[normal])
        self.assertEqual(node.kind("placed-batch").pieces(),[normal])
        with closing(sqlite3.connect(self.b.path)) as db:
            for name in ("batches","batch_members","quotes","placed_batches"):
                self.assertEqual(db.execute(f"SELECT count(*) FROM compact_gold_{name}").fetchone()[0],0)
        self.assertFalse(self.b.batches.has_canonical(self.winner,self.b._head()))
        with self.assertRaises(mesh.InvalidScope):
            self.b.batches.require((G,P,self.winner),self.root)

    def test_active_only_and_no_recurring_core_or_candidate_reads(self):
        node = wire(self.b,{},1)
        relay, transport = node.relay,node.relay.relay
        relay.publish_kinds()
        self.assertEqual(transport.snapshot()["pieces"],1)
        with patch.object(self.b,"_call",side_effect=AssertionError), patch.object(
                self.b.batches,"public_candidates",side_effect=AssertionError):
            for _ in range(3):
                self.assertEqual(len(node.kind("placed-batch").pieces()),1)
        self.b.tip = f.FORK
        self.b.roots[f.FORK] = '77'*32
        relay.publish_kinds()
        self.assertEqual(transport.snapshot()["pieces"],0)
        self.assertEqual(relay.reannounce(["placed-batch"]),0)
        self.b.tip = B
        relay.publish_kinds()
        self.assertEqual(transport.snapshot()["pieces"],1)
        self.b.advance(166,self.root)
        relay.publish_kinds()
        self.assertEqual(transport.snapshot()["pieces"],1)
        cache = node.kind("placed-batch")._candidates
        retained = cache.bytes
        self.b.advance(22,self.root)
        relay.publish_kinds()
        self.assertEqual(cache.bytes,retained)  # returning to the same block cannot charge twice
        self.b.advance(167,self.root)
        relay.publish_kinds()
        self.assertEqual(transport.snapshot()["pieces"],0)
        self.assertEqual(relay.reannounce(["placed-batch"]),0)
        self.assertEqual(relay.stats["errors"],0)

    def test_no_proof_without_complete_matching_reports(self):
        self.b.roots[B] = '89'*32
        self.assertEqual(self.b.relay.pieces(),[])
        self.b.roots[B] = self.root
        with closing(sqlite3.connect(self.b.path)) as db,db:
            db.execute("DELETE FROM compact_gold_reports WHERE request_id=?",(PUBLIC[0][0],))
        other = Peer22(self.b.path,tip=B)
        other.advance(22,self.root)
        self.assertEqual(other.relay.pieces(),[])
        self.assertEqual(PlacedChunkKind(other).pieces(),[])

    def test_core_busy_then_return(self):
        with patch.object(self.b.batches,"block_report_root",side_effect=f.CoreObservationError("missing")):
            self.assertEqual(self.b.relay.pieces(),[])
        self.assertEqual(len(self.b.relay.pieces()),1)

    def test_candidate_fits_only_after_splitting_with_owners(self):
        path = Path(self.enterContext(tempfile.TemporaryDirectory()))
        origin, active = (Peer22(path/f"{n}.sqlite",tip=P) for n in range(2))
        rows = [(f.f.lane_request(G,G,n),f"{n:016x}",0,"aa"*400,
                 f"{n+10:064x}",f"{n+20:064x}","staged") for n in range(60)]
        for peer in (origin,active):
            peer.staged(rows)
        root = origin.batches.prepare(dict(head_hash=P,request_id=rows[0][0]))["commitment"]
        candidate, = BatchKind(origin).pieces()
        batch = BatchKind(active)
        self.assertIs(batch.verify(candidate),True)
        batch.deliver(candidate)
        active.advance(22,root)
        node = wire(active,{},1)
        for _ in range(2):
            node.relay.publish_kinds()
        self.assertEqual(node.relay.reannounce(["placed-batch"]),0)
        self.assertEqual(node.relay.reannounce(["placed-chunk"]),2)
        active.tip = f.FORK
        active.roots[f.FORK] = '77'*32
        node.relay.publish_kinds()
        self.assertEqual(node.relay.reannounce(["placed-chunk"]),0)
        self.assertEqual(node.relay.stats["errors"],0)
