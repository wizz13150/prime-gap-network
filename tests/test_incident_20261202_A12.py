"""A12 — Le cycle Full retrouve Work local sans audit ni intervention de l'interface."""
from time import perf_counter
from unittest.mock import patch

from incident_reprise_a import WorkResume, fx


class LocalRecovery(WorkResume):
    def test_interruption_between_tickets_restarts_computation_without_an_audit(self):
        client, audit = self.worker.client, self.handoff()
        self.assertFalse(client.door_dialogue)
        status, send = client._status_observation, client._exchange_with_gateway
        exchange = client._exchange_at
        waits, probes = [], []

        def observe(**options):
            result, relay = status(**options)
            return dict(result, ticket_work_rounds=1 + len(self.receipts)), relay

        def post(method, route, schema, payload):
            if self.receipts and not waits:
                return self.status_code(503, "not_ready", method, route, schema, payload)
            return send(method, route, schema, payload)

        def direct(endpoint, method, route, schema, payload):
            if route == "/v1/owned-ticket-state":
                self.assertEqual((method, schema), ("POST", "PGN_LIGHT_TICKET_STATE_V1"))
                return {"taken": False}
            return exchange(endpoint, method, route, schema, payload)

        def publish(*args, **kwargs):
            self.publish(*args, **kwargs)
            if len(self.receipts) == 1:
                self.harness.home.settled = [fx.RANGE]
                self.harness.home.g.tip = fx.exp.BLOCK

        client._status_observation = observe
        client._exchange_with_gateway = post
        client._exchange_at = direct
        audit.open_audit_round = lambda head: probes.append((head, len(self.retries), len(waits))) or ()
        audit.compute = lambda *a, **kw: self.fail("no audit is available")
        end = perf_counter() + 5
        with patch.object(fx.cycle, "_wait_to_retry", lambda seconds, stopping, woken=None: waits.append(seconds)):
            self.worker.stream_gold_plans(fx.CHAIN, 0, self.engine,
                                          lambda: len(self.receipts) >= 2 or len(waits) > 2 or perf_counter() >= end,
                                          audit_handoff=audit, publish_report=publish)
        self.assertTrue(self.retries)
        self.assertTrue(all(error.http_status == 503 for error in self.retries))
        self.assertTrue(any(head == fx.exp.BLOCK and retries and not paused for head, retries, paused in probes))
        self.assertEqual(len(waits), 1)
        self.assertEqual([row[0] for row in self.receipts], [0, 1])
        self.assertEqual([row[1]["range"] for row in self.receipts], [str(fx.RANGE), str(fx.RANGE + 1)])
        self.assertEqual(len(self.computed), 2)
        self.assertNotEqual(*self.computed)
