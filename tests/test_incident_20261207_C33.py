"""C33 — Une confirmation concurrente et une panne de consultation ne doivent pas figer le calcul."""
from time import monotonic
import unittest
from unittest.mock import patch

import test_gold_audit_settled_elsewhere as fx
from incident_gold_refus import Session, assignment, plan


class CompetingReport(unittest.TestCase):
    def test_silent_audit_gateway_keeps_copy_and_next_ticket_starts(self):
        audit = fx.WorkerSetsTheCopyAside()
        self.addCleanup(audit.doCleanups)
        audit.setUp()
        session = Session(audit.root, fx.OWNER, 3, chain=fx.GENESIS, head=fx.HEAD)
        handoff = audit.handoff
        handoff.client = session.client
        handoff.cycle = session.miner
        handoff._files = session.miner._report_state_lock
        session.client._exchange = audit.gateway
        saved = {path: path.read_bytes() for path in (audit.root / "compact-audits").glob("*.json")}
        self.assertEqual(len(saved), 2)
        audit.gateway.confirmed[fx.SETTLED] = fx.settled_for(fx.NEXT_HOLDER, fx.HEAD_HEIGHT - 1)
        self.assertTrue(all(row == [fx.PENDING] for row in audit.scan(fx.HEAD, 5)))
        self.assertEqual(audit.questions(fx.SETTLED), 2)
        self.assertEqual(audit.messages, [fx.SET_ASIDE])

        calls = []

        def timeout(method, route, schema, payload):
            calls.append(payload["request_id"])
            raise plan.client.WorkServiceUnavailable("Work-service connection failed")

        # A relay no longer answers report lookups. The Work request itself remains available.
        session.client._exchange = timeout
        handoff.open_audit_round = lambda head: ()
        handoff.take_gold_batch = lambda *a, **kw: ()
        with patch.object(fx.worker_module, "monotonic", monotonic):
            session.run(lambda payload: assignment(fx.GENESIS, 403), lambda: bool(session.delivered),
                        handoff=handoff)
        self.assertEqual(session.delivered, [(3, "403")])
        self.assertIn(fx.PENDING, calls)
        self.assertNotIn(fx.SETTLED, calls)
        self.assertEqual(session.events, ["computing", "computed"])
        self.assertEqual({path: path.read_bytes() for path in saved}, saved)
        session.client._exchange = audit.gateway
        self.assertEqual(audit.scan(fx.HEAD, 0.5), [[fx.PENDING]])
        self.assertEqual(audit.questions(fx.SETTLED), 2)
        # Reorganisation removes the competing confirmation. Both reports become visible again.
        audit.gateway.confirmed.clear()
        [restored] = audit.scan(fx.NEXT_HEAD, 0.5)
        self.assertCountEqual(restored, [fx.SETTLED, fx.PENDING])
