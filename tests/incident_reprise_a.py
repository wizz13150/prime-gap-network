"""Common fixtures for A10/A12/A14/A20. No network, native worker or real Core."""
import json
import unittest
from unittest.mock import patch

import test_dispatch_recovery as fx
import test_audit_offer_refused as wire


class WorkResume(unittest.TestCase):
    def setUp(self):
        harness = self.harness = fx.DispatchRecovery()
        self.addCleanup(harness.doCleanups)
        harness.setUp()
        self.worker = harness.miner(full=True)
        self.cursor = harness.folder / "planned-work-cursor.json"
        self.computed, self.receipts, self.retries = [], [], []
        self.worker.client._observe_work_retry = self.retries.append

    def engine(self, job):
        self.computed.append(job["ticket_id"])
        body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", start=job["start"], end=job["end"],
                    positions=str(int(job["end"]) - int(job["start"])), ticket_id=job["ticket_id"],
                    policy_sha256=job["threshold_policy"]["sha256"], counts=["1"] + ["0"] * 99, best=[])
        return dict(body=body, sha256=fx.digest(body), network_accepted=False)

    def publish(self, anchor, number, work, root, **kwargs):
        self.assertEqual(anchor, fx.CHAIN)
        path = self.worker._planned_report_path(work["ticket"])
        sealed = path.read_bytes()
        self.assertEqual(json.loads(sealed)["report_root"], root)
        self.receipts.append((number, work, root, path, sealed))

    def status_code(self, code, error, method, route, schema, payload):
        """Use the real error decoder and observer on a synthetic HTTP response."""
        self.assertEqual((method, route), ("POST", "/v1/planned-work"))
        self.assertIn("ticket_authorization", payload)
        reply = wire.Reply(code, {"schema": "PGN_LIGHT_ERROR_V1", "error": error})
        with patch.object(fx.client, "HTTPSConnection", wire.connection_answering(reply)), \
                patch.object(fx.client, "certificate_key_pin", lambda cert: wire.ENDPOINT[2]):
            return self.worker.client._exchange_at(wire.ENDPOINT, method, route, schema, payload)

    def handoff(self):
        audit = wire.worker.CompactAuditHandoff(self.worker, None, None, self.fail)
        audit.open_audit_round = lambda head: ()
        audit.prepare_gold_candidates = lambda *a, **kw: None
        audit.take_gold_batch = lambda *a, **kw: ()
        audit.replay_pending_replies = lambda stopping: None
        return audit
