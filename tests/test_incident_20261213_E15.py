"""A signed answer needs a positive acknowledgement for that exact report."""
from unittest.mock import patch
from incident_audits_dialogue import Dialogue, OpeningKind, AnswerKind, f, report
from light_work_client import WorkServiceUnavailable


class MovedTip(Dialogue):
    def test_wrong_ack_refusal_and_two_tip_changes(self):
        r = report(220)
        self.core.include(r, 76)
        self.start([r], 77)
        self.transfer(OpeningKind, self.a, self.b)
        miner = self.miner(self.b, f.AUDITOR)
        job, = miner.open_audit_round(self.core.head)
        for reply in (dict(request=r.request, accepted=False),
                      dict(request=report(221).request, accepted=True)):
            with patch.object(self.b, "exchange_open_audit", return_value=reply):
                self.assertFalse(miner.compute(job))
        calls = []

        def move(h, action, body):
            self.assertEqual((h, action, body['request']), (self.core.head, 'answer', r.request))
            calls.append(h)
            self.core.move(self.core.height+1)
            raise WorkServiceUnavailable('head moved')

        with patch.object(self.b, 'exchange_open_audit', side_effect=move):
            self.assertFalse(miner.compute(job))
        self.assertEqual(calls, [self.core.at(77), self.core.at(78)])
        self.assertFalse(AnswerKind(self.b.open_audits).pieces())
        self.assertTrue(miner.compute(job))
        self.assertEqual(len(AnswerKind(self.b.open_audits).pieces()), 1)
