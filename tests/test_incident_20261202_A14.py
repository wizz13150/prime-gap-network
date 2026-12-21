"""A14 — Un audit reste accessible après le refus de la demande de ticket."""
from time import perf_counter
from types import SimpleNamespace
from unittest.mock import patch

from incident_reprise_a import WorkResume, fx, wire


class AuditOnRefusal(WorkResume):
    def test_checked_head_serves_an_audit_and_keeps_ticket_http_failure(self):
        audit = self.handoff()
        heads, done, waits, status = [], [], [], []
        one = SimpleNamespace(expires_at=None)

        def available(head):
            heads.append(head)
            return (one,) if len(heads) == 1 else ()

        def compute(job, *, submit=None):
            self.assertIs(job, one)
            self.assertTrue(self.retries)
            self.assertFalse(waits)
            done.append(self.retries[-1])

        self.worker.client._exchange_with_gateway = lambda *args: self.status_code(503, "not_ready", *args)
        self.worker.on_unassigned = status.append
        audit.open_audit_round = available
        audit.compute = compute
        end = perf_counter() + 5
        with patch.object(fx.cycle, "_wait_to_retry", lambda seconds, stopping, woken=None: waits.append(seconds)):
            self.worker.stream_gold_plans(fx.CHAIN, 0, self.engine,
                                          lambda: len(waits) >= 4 or len(heads) > 8 or perf_counter() >= end,
                                          audit_handoff=audit, publish_report=self.publish)
        self.assertEqual(len(done), 1)
        [refusal] = done
        self.assertEqual(refusal.observation, dict(host=wire.ENDPOINT[0], port=wire.ENDPOINT[1],
                                                   route="/v1/planned-work", http_status=503))
        self.assertTrue(all(head == self.harness.home.g.tip for head in heads))
        self.assertEqual(status, ["HTTP 503"])
        self.assertFalse(self.computed)
        self.assertFalse(self.cursor.exists())
