"""D40 through the normal stream caller and a fresh audit handoff."""
import sqlite3,tempfile,time,threading,unittest,json
from contextlib import closing
from pathlib import Path
from types import SimpleNamespace
import test_opening_place as public
import test_expired_self_reports as exp
from compact_audit_worker import CompactAuditHandoff,OpenAuditJob
from light_ticket_cycle import LightTicketCycle
from report_commitment import digest

def report(job):
    body=dict(schema='PGN_HORIZON_COMPUTED_REPORT_V1',ticket_id=job['ticket_id'],
        start=job['start'],end=job['end'],positions=str(int(job['end'])-int(job['start'])),
        counts=['0']*100,best=[],policy_sha256=job['threshold_policy']['sha256'])
    return dict(body=body,sha256=digest(body),network_accepted=False)

class D40Caller(unittest.TestCase):
    def test_partial_second_slot_allows_search_then_reuses_only_complete_first_slot(self):
        tmp=tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        home=Path(tmp.name)
        width=250_000_000_000_000
        def scope(n):
            start=150_000_000_000_000_000_000+n*width
            return dict(start=str(start),end=str(start+width),target_numerator='29',target_denominator='1')
        piece=exp.reservation(20,public.OTHER,issued=int(time.time()))
        assignment=dict(scope(20),ticket=piece.ticket_hex(),request_id=piece.request,
                        assigned_ticket=piece.lease_wire(),range=20,issued_round=0)
        opening=public.signed_opening(public.TICKET,None)
        job=OpenAuditJob(opening,dict(scope(public.TICKET.range_number),ticket='1'*64))
        status=dict(ready=True,head_hash=public.TIP,head_height=18,ticket_plan={'anchor':exp.ANCHOR})
        calls=[];notes=[];sigs=[];sends=[];events=[]
        def observe(*args,check_head,**kwargs):
            check_head(status)
            return public.TIP,assignment
        client=SimpleNamespace(door_dialogue=True,genesis=public.CHAIN,status=lambda:status,
                               observe_planned_work=observe)
        def sign(message):
            sig=public.stand_in(public.OTHER,message)
            sigs.append(sig)
            return sig
        def load_cycle():
            return LightTicketCycle(client,actor='offline',actor_script=public.OTHER,
                   sign=sign,state=home,verify=lambda actor,msg,sig: public.stand_in(actor,msg)==sig)
        def jobs(partitions):
            calls.append(tuple(j['ticket_id'] for j in partitions))
            values=[report(p) for p in partitions]
            if len(calls)==2:
                values[-1]['scientific_finalization_pending']=True
                events.append('provisional')
            return values
        def deliver(head,verb,body):
            self.assertEqual((head,verb),(public.TIP,'answer'))
            sends.append(body)
            return dict(request=body['request'],accepted=True)
        def handoff(cycle):
            audit=CompactAuditHandoff(cycle,jobs,cycle.verify,notes.append)
            audit._open_audit_exchange=deliver
            return audit
        cycle=load_cycle()
        audit=handoff(cycle)
        audit.request_lookup=lambda **k:SimpleNamespace(asked_at=time.monotonic(),finished=threading.Event())
        prepare=iter([[job]])
        audit.prepare_audits=lambda *args: next(prepare,[])
        def search(ticket):
            self.assertEqual(ticket['ticket_id'],assignment['ticket'])
            self.assertEqual(len(sigs),1)
            self.assertEqual(sends,[])
            self.assertIn('Gold audit calculation could not be retained',notes)
            events.append('ticket')
            return report(ticket)
        def publish(anchor,n,work,root,**kw):
            self.assertEqual(work['ticket'],assignment['ticket'])
            events.append('published')
        cycle.stream_planned(exp.ANCHOR,0,search,lambda:False,audit_handoff=audit,
                     publish_report=publish,follow_gold_plan=True,round_limit=1)
        self.assertEqual(events,['provisional','ticket','published'])
        self.assertTrue(cycle._planned_report_path(assignment['ticket']).is_file())
        self.assertEqual(json.loads((cycle.outbox.root/f'planned-work-cursor-{exp.ANCHOR}.json').read_bytes())['round'],1)
        with closing(sqlite3.connect(cycle.outbox.root/'open-audit-answers.sqlite3')) as db:
            self.assertEqual(db.execute('SELECT slot FROM slots').fetchall(),[(0,)])
        self.assertTrue(handoff(load_cycle()).compute(job))
        self.assertEqual(len(calls),3)
        self.assertEqual(calls[1],calls[2])
        self.assertNotEqual(calls[0],calls[1])
        self.assertEqual(len(sigs),2)
        self.assertEqual(len(sends),1)
        self.assertEqual([x['signature'] for x in sends[0]['answers']],sigs)
