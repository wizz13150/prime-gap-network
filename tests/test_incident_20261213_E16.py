"""The status output can disappear between calculation and a gateway refusal."""
from contextlib import redirect_stdout
from io import StringIO
from unittest.mock import patch
import desktop_light_worker
from incident_audits_dialogue import Dialogue, OpeningKind, f, report


class ClosedStatus(Dialogue):
    def test_refusal_after_ui_close_then_successful_answer(self):
        r = report(220)
        self.core.include(r, 76)
        self.start([r], 77)
        self.transfer(OpeningKind, self.a, self.b)
        miner = self.miner(self.b, f.AUDITOR)
        miner.status = desktop_light_worker.status
        job, = miner.open_audit_round(self.core.head)
        pending = []
        self.assertTrue(miner.compute(job, submit=pending.append))
        output = StringIO()
        output.close()
        with redirect_stdout(output):
            with patch.object(self.b, 'exchange_open_audit', return_value=dict(request=r.request, accepted=False)):
                self.assertFalse(pending.pop()())
            self.assertTrue(miner.compute(job))
        self.respond(self.b, f.OTHER, {r.request})
        self.assertIsNotNone(self.qualify(self.b, {r.request}))
