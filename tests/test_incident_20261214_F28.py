"""Recreate timing, not unrecorded identities. Retrying a delivery must not recompute."""
from unittest.mock import patch
from incident_audits_dialogue import Dialogue, f, AnswerKind, OpeningKind, report
from light_work_client import WorkConnectionError


class EventIdentity(Dialogue):
    def test_1085_and_1009_lost_ack_keeps_slot_identity(self):
        for number,delay in ((1085,.30),(1009,16.0)):
            r=report(number)
            h=321 if number==1085 else 325
            self.core.include(r,h)
            self.start([r],h+1)
            self.transfer(OpeningKind,self.a,self.b)
            miner=self.miner(self.b,f.AUDITOR)
            job,=[j for j in miner.open_audit_round(self.core.head) if j.opening.subject==r.request]
            queue=[]
            self.assertTrue(miner.compute(job,submit=queue.append))
            send,=queue
            exchange=self.b.exchange_open_audit
            def lost(*args):
                exchange(*args)
                raise WorkConnectionError("ack lost")
            with patch.object(self.b,"exchange_open_audit",side_effect=lost):
                self.assertFalse(send())
            self.assertEqual(miner.cycle.computations,1)
            pair=self.b.open_audits.answers[r.request][f.AUDITOR][0]
            key=lambda a:(r.request,job.opening.subject,tuple(job.opening.partitions[a["slot"]]),
                          a["slot"],f.AUDITOR,miner.cycle.computations)
            events=[(0,key(pair[0])),(delay/2,key(pair[1]))]
            if number==1085:
                self.assertTrue(send())
                events.append((delay,key(self.b.open_audits.answers[r.request][f.AUDITOR][0][0])))
            self.assertEqual({a["slot"] for a in pair},{0,1})
            self.assertEqual(len({event for _,event in events}),2)
            self.assertEqual(miner.cycle.computations,1)
            self.assertFalse([j for j in miner.open_audit_round(self.core.head) if j.opening.subject==r.request])
