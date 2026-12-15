"""A fresh node has only Core's ordinary report projection for 35 retained rows."""
import unittest
from types import SimpleNamespace
import test_gold_audit_settled_elsewhere as local
import test_ticket_audit_confirmed as core
from compact_gold_batches import CompactGoldBatches, _TicketWithoutBatch
from ticket_intent import _id, _script, _tagged_hash


class Unbound(unittest.TestCase):
    def test_only_the_divergent_local_copy_can_trigger_a_new_request(self):
        f=local.WorkerSetsTheCopyAside()
        f.setUp()
        self.addCleanup(f.doCleanups)
        samples=dict(f.states)
        for i in range(33):
            key=f"{1024+i:064x}"
            s=samples[key]=local.state_of(key,i+3)
        for key,s in samples.items():
            del s["early_pledge"],s["early_opening"]
            local.compact_report_path(f.root,key).write_bytes(local.canonical_bytes(s)+b"\n")
        divergent=next(reversed(samples))
        batch=object.__new__(CompactGoldBatches)
        def lookup(method,args):
            request=args[-1]
            r=local.report_of(samples[request])
            subject=_tagged_hash("PGN/GOLD/TICKET-AUDIT/1",_id(request)+_script(r.owner))
            key=_tagged_hash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1",_id(r.chain)+_id(subject))
            root=r.identity[::-1].hex() if request!=divergent else "ee"*32
            return dict(core.ticket_view(
                 report=dict(request_id=key,miner_script=r.owner,ticket_request=request,report_root=root),
                 audit=dict(request_id=key,certified_owner=r.owner,ticket_request=request,
                            certified_report=root,details_root=r.scientific_root,challenge_anchor=core.ANCHOR)), request_id=request,state=dict(bestblockhash=local.HEAD))
        batch.gateway=SimpleNamespace(genesis=local.GENESIS,_call=lookup)
        def observe(head,r,**kw):
            with self.assertRaises(_TicketWithoutBatch) as caught:
                batch._confirmed_report(head,r.request)
            return dict(inclusion=None,unbound_ticket=caught.exception.hint)
        staged=[]
        f.handoff.client.observe_compact_report=observe
        f.handoff.client.stage_compact_report=lambda anchor,head,r,sig:staged.append(r.request)
        f.handoff.cycle.sign=lambda challenge:"01"
        self.assertEqual(len(list(f.handoff._active())),35)
        for _ in range(8):
            list(f.handoff._inspect(local.HEAD,rebind=True))
        self.assertEqual(staged,[divergent])
        self.assertEqual(len(list(f.handoff._active())),35)
