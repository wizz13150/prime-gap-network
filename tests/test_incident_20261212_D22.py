"""Read the same proof by display identifier and request on either side of the beacon."""
from incident_audits_dialogue import Dialogue, report, f
from types import SimpleNamespace
import test_issued_tickets_listed as i


class OwnProof(Dialogue):
    def test_placed_report_has_its_own_detail_before_beacon(self):
        r=report(251)
        self.core.move(317)
        self.batch(self.a,[r],317)
        self.start([r],317)
        fixture=i.OwnReservation()
        g=fixture.gateway([])
        del g._append_chain_claims
        g.open_audits=self.a.open_audits
        g._ready_head=lambda *a:dict(head_hash=self.core.head,head_height=317,ready=True)
        rpc=g._call
        def call(method,args):
            v=rpc(method,args)
            v['state'].update(bestblockhash=self.core.head,height=317)
            return v
        g._call=call
        def page(key=None):
            return g.work_view(dict(kind='tickets',offset=0,limit=1,head_hash=self.core.head,**(dict(request_id=key) if key else {})))['view']
        row,=page()['state']['leases']
        for key in (r.request,row['request']):
            evidence=page(key)
            self.assertEqual(evidence['state']['leases'][0]['ticket_request'],r.request)
            self.assertEqual(evidence['reports'][0]['commitment_block'],self.core.at(317))
            self.assertEqual(evidence['audits'][0]['request_id'],key)
        self.assertFalse(page('fe'*32)['state']['leases'])
