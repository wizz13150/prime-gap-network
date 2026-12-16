"""#GR. Two SQLite databases, no host, process or network."""
import sqlite3
import threading
import unittest
from unittest.mock import patch
import test_gold_production_cycle as m
import light_ticket_cycle as cycle
from relay_gold import PlacedBatchKind

exp = m.exp


class Pair(unittest.TestCase):
    def peer_interrupted(self, *, late=False):
        x = self.flow = m.ProductionCycle()
        x.setUp()
        self.addCleanup(x.doCleanups)
        x.expire()
        with patch.object(x.fixture.handoff, 'prepare_batch', side_effect=m.h440.WorkConnectionError('H440')):
            with self.assertRaises(m.h440.WorkConnectionError):
                x.produce(1353)
        f, p = x.f, x.p
        self.request=p.work['request_id']
        self.report=r=x.core.reports[self.request]
        signed=dict(anchor=exp.ANCHOR, actor_script=r.owner, round=0, head_hash=exp.PARENT, count_root=r.count_root,
                    scientific_root=r.scientific_root,assigned_ticket=r.assigned_ticket,
                    signature=exp.sign(r.owner,r.challenge(exp.PARENT)))
        uri="file:gr-peer?mode=memory&cache=shared"
        peer=sqlite3.connect(uri)
        self.addCleanup(peer.close)
        self.assertEqual(peer.execute("PRAGMA database_list").fetchone()[2],"")
        winner=exp.Gateway(uri, lambda:f.now)
        winner._head=x.core.head
        winner._call=x.core.call
        winner.window=f.g.window=[1353,1475]
        winner.planned_work=f.g.planned_work
        second=exp.reservation(1475, exp.BOB, issued=f.now)
        for payload in (signed,f.payload(second)):
            self.assertTrue(winner.gold_settlement.stage_report(payload)['report_staged'])
        batches=winner.gold_settlement.batches
        group=batches.prepare(dict(head_hash=exp.PARENT, request_id=second.request))
        with peer:
            batches.accept(peer,(exp.CHAIN,exp.PARENT,second.request),group['commitment'],exp.BLOCK,441)
        x.core.blocks.append(exp.BLOCK)
        f.g.roots[exp.BLOCK]=group['commitment']
        winner.tip=f.g.tip=p.client.gold_followup_head=exp.BLOCK
        f.now += exp.HOUR-934
        def call(op,args):
            result=x.core.call(op,args)
            if op=='getblockheader' and args[0]==exp.BLOCK:
                result['previousblockhash']=exp.PARENT
            return result
        winner._call=f.g._call=call
        packet,=PlacedBatchKind(winner).pieces()
        receiver=PlacedBatchKind(f.g)
        self.assertIs(receiver.verify(packet),True)
        def deliver():
            receiver.deliver(packet)
            self.assertTrue(f.settlement.batches.report_place(r.request,r.owner,441,r,strict=True))
            self.assertFalse(f.settlement.batches.has_canonical(r.request,x.core.head()))
            self.assertIsNone(p.client.observe_compact_report(exp.BLOCK,r)['inclusion'])
        self.deliver=deliver
        if not late:
            deliver()
        return f,p

    def resume(self):
        return self.flow.p.miner.publish_audited_gold_followup(
            'offline', publication_lock=threading.Lock(),audit_handoff=self.flow.fixture.handoff)

    def test_normal_callback_with_verified_peer_placement(self):
        f,p=self.peer_interrupted()
        result=self.flow.fixture.publish()
        self.assertTrue(result and result['accepted'])
        p.client.submit_planned_gold.assert_called_once()

    def test_first_claim_from_a_peer_placement(self):
        f,p=self.peer_interrupted()
        result=self.resume()
        self.assertTrue(result and result['accepted'])
        p.client.submit_planned_gold.assert_called_once()

    def test_automatic_late_delivery_on_same_head(self):
        f,p=self.peer_interrupted(late=True)
        with patch("light_ticket_cycle.monotonic", return_value=1000):
            self.assertIsNone(self.resume())
        p.client.submit_planned_gold.assert_not_called()
        self.deliver()
        with patch("light_ticket_cycle.monotonic", return_value=1000):
            self.assertIsNone(self.resume())
        self.assertEqual(p.client.stage_compact_report.call_count, 2)
        with patch("light_ticket_cycle.monotonic", return_value=1000+cycle.ASSIGNMENT_CHECK_SECONDS):
            result=self.resume()
        self.assertTrue(result and result['accepted'])
        p.client.submit_planned_gold.assert_called_once()

    def test_delivery_less_than_one_assignment_interval_before_e(self):
        f, p = self.peer_interrupted(late=True)
        f.now += 934 - 50
        with patch("light_ticket_cycle.monotonic", return_value=1000):
            self.assertIsNone(self.resume())
        f.now += 1
        self.deliver()
        f.now += 24
        with patch("light_ticket_cycle.monotonic", return_value=1025):
            result = self.resume()
        self.assertTrue(result and result["accepted"])
        p.client.submit_planned_gold.assert_called_once()
