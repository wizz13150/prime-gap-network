"""Two real gateway views of a retained Gold at the same head, offline."""
import json,sqlite3,unittest
from unittest.mock import patch
import test_gr_perte_accuse as fixture
from light_ticket_cycle import ASSIGNMENT_CHECK_SECONDS
from receipt_budget_contract import real_receipt_request
from relay_gold import PlacedBatchKind
m=fixture.m
exp=m.exp

class LegacyAtSameHeight(unittest.TestCase):
    def setup_pair(self,ticket):
        case=self.x=fixture.LostStageReply()
        self.addCleanup(case.doCleanups)
        f,p=case.interrupted(ticket)
        self.initial=case.legacy_state()
        state=json.loads(self.initial)
        self.assertNotIn('staged_parent',state)
        self.assertNotIn('gold_stage_attempt',state)
        first=case.fixture.flow
        reader=self.reader=first.reader
        report=self.report=case.fixture.report
        uri='file:gr-signature-door?mode=memory&cache=shared'
        db=sqlite3.connect(uri)
        self.addCleanup(db.close)
        self.assertEqual(db.execute('PRAGMA database_list').fetchone()[2],'')
        relay=self.relay=exp.Gateway(uri,lambda:f.now)
        relay._head=first.core.head
        relay.tip=f.g.tip
        relay.window=f.g.window
        relay.gold_audit_anchor_recovery_at=f.g.gold_audit_anchor_recovery_at
        relay.gold_followups_at=f.g.gold_followups_at
        relay.gold_audit_centiles_at=f.g.gold_audit_centiles_at
        relay.planned_work=f.g.planned_work
        def call(op,args):
            result=first.core.call(op,args)
            if op=='getblockheader' and args[0]==exp.BLOCK:
                result['previousblockhash']=exp.PARENT
            return result
        relay._call=f.g._call=call
        packet,=PlacedBatchKind(f.g).pieces()
        receiver=PlacedBatchKind(relay)
        self.assertIs(receiver.verify(packet),True)
        receiver.deliver(packet)
        index=relay.gold_settlement.batches
        self.assertTrue(index.report_place(report.request,report.owner,441,report,strict=True))
        self.assertFalse(index.has_canonical(report.request,first.core.head()))
        self.assertTrue(f.settlement.batches.has_canonical(report.request,first.core.head()))
        self.up=True
        self.calls=[]
        reader._gateways=('relay','signed')
        reader._preferred='relay'
        reader._gold_followup_heads={k:exp.BLOCK for k in reader._gateways}
        del reader._exchange
        def transport(endpoint,method,route,schema,payload):
            self.calls.append((endpoint,route))
            if route=='/v1/status':
                if endpoint=='relay' and not self.up:
                    raise m.h440.WorkConnectionError('relay disconnect')
                return first.core.head()
            if endpoint=='relay':
                self.assertEqual(route,'/v1/planned-gold-inclusion')
                return index.inclusion(payload)
            return first.request(method,route,schema,payload)
        reader._exchange_at=transport
        def status():
            s=reader._exchange('GET','/v1/status','unused')
            p.client.preferred_gateway=reader.preferred_gateway
            p.client.collect_compact_receipts.return_value=(None,reader.preferred_gateway)
            p.client.collect_compact_receipts.side_effect=real_receipt_request
            p.client.gold_followup_head=reader.gold_followup_head
            return s
        p.client.status.side_effect=status
        self.assertEqual(status()['head_hash'],exp.BLOCK)
        self.assertIsNone(reader.observe_compact_report(exp.BLOCK,report)['inclusion'])
        self.assertEqual(reader.preferred_gateway,'relay')
        return f,p

    def change_door(self):
        self.up=False
        self.assertEqual(self.x.p.client.status()['head_hash'],exp.BLOCK)
        self.assertEqual(self.reader.preferred_gateway,'signed')
        obs=self.reader.observe_compact_report(exp.BLOCK,self.report)
        placed=obs['inclusion']
        self.assertEqual(placed['block'],exp.BLOCK)
        self.assertTrue(self.x.p.miner.verify(self.report.owner,
            self.report.challenge(placed['parent']),placed['signature']))
        self.assertIsNone(obs['confirmed_report'])
        self.calls.clear()

    def first(self,ticket,remaining):
        f,p=self.setup_pair(ticket)
        f.now+=exp.HOUR-remaining
        self.calls.clear()
        with patch('light_ticket_cycle.monotonic',return_value=1000):
            self.assertIsNone(self.x.resume())
        self.assertEqual(self.calls.count(('relay','/v1/planned-gold-inclusion')),2)
        self.assertEqual(self.x.path.read_bytes(),self.initial)
        self.assertEqual(p.client.stage_compact_report.call_count,1)
        p.client.submit_planned_gold.assert_not_called()
        return f,p

    def switch(self,ticket):
        f,p=self.first(ticket,934)
        self.change_door()
        f.now+=ASSIGNMENT_CHECK_SECONDS-1
        with patch('light_ticket_cycle.monotonic',return_value=1000+ASSIGNMENT_CHECK_SECONDS-1):
            self.assertIsNone(self.x.resume())
        self.assertFalse(any(url=='/v1/planned-gold-inclusion' for _,url in self.calls))
        f.now+=1
        with patch('light_ticket_cycle.monotonic',return_value=1000+ASSIGNMENT_CHECK_SECONDS):
            self.x.verify_accepted()
        self.assertIn(('signed','/v1/planned-gold-inclusion'),self.calls)

    def test_1354_same_head(self):
        self.switch(1354)

    def test_1479_same_head(self):
        self.switch(1479)

    def test_first_proof_near_deadline(self):
        f,p=self.first(1479,10)
        self.change_door()
        f.now+=5
        with patch('light_ticket_cycle.monotonic',return_value=1005):
            self.x.verify_accepted()

    def test_merkle_never_authorizes_a_claim_and_only_settlement_checked_at_expiry(self):
        f,p=self.first(1479,600)
        self.calls.clear()
        f.now+=ASSIGNMENT_CHECK_SECONDS
        with patch('light_ticket_cycle.monotonic',return_value=1000+ASSIGNMENT_CHECK_SECONDS):
            self.assertIsNone(self.x.resume())
        self.assertEqual(self.calls.count(('relay','/v1/planned-gold-inclusion')),2)
        self.change_door()
        f.now+=600-ASSIGNMENT_CHECK_SECONDS
        with patch('light_ticket_cycle.monotonic',return_value=1600):
            self.assertIsNone(self.x.resume())
        # The settlement query also uses this route. No second placement
        # query may start after E, even when a signed inclusion is available.
        self.assertEqual(self.calls.count(('signed','/v1/planned-gold-inclusion')),1)
        self.assertEqual(p.client.stage_compact_report.call_count,1)
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()
        self.assertEqual(self.x.path.read_bytes(),self.initial)
        self.assertEqual(self.x.journal.read_bytes(),self.x.original)
