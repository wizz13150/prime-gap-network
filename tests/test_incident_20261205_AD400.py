"""AD400 — Motifs simulés. Le corps des deux refus historiques n'est pas disponible."""
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from incident_gold_refus import Session, assignment, plan


class IndependentRefusals(unittest.TestCase):
    def test_isolated_workers_retain_their_own_wire_round_and_known_refusal_then_progress(self):
        folder = Path(self.enterContext(TemporaryDirectory()))
        workers = [Session(folder / str(i), "0014" + str(i) * 40, 100 + i) for i in (1, 2)]
        reasons = ["invalid_scope", "invalid_json"]
        self.assertEqual(workers[0].head["head_hash"], workers[1].head["head_hash"])
        self.assertTrue(all(w.head["ready"] and w.head["work_issuer_ready"] for w in workers))
        for instance, reason in zip(workers, reasons):
            def answer(payload):
                if len(instance.waits) < 3:
                    return 400, reason
                return assignment(plan.GENESIS, instance.number)

            instance.run(answer, lambda: bool(instance.delivered))
            self.assertEqual(instance.delivered, [(instance.number, str(instance.number))])
            self.assertIn("HTTP 400", instance.events)
        for instance, reason in zip(workers, reasons):
            self.assertTrue(instance.failure.is_file(), "the Work retry observer never received HTTP 400")
            failure = json.loads(instance.failure.read_bytes())
            self.assertTrue(failure["retrying"])
            observation = failure["work_observation"]
            self.assertEqual(observation["http_status"], 400)
            self.assertEqual(observation["route"], "/v1/planned-work")
            self.assertEqual(observation["error"], reason)
            self.assertEqual(observation["logical_round"], instance.number)
            self.assertEqual(observation["wire_round"], instance.requests[0])
            self.assertEqual(observation["head_hash"], plan.HEAD)
            self.assertEqual(observation["work_epoch"], plan.EPOCH)
            self.assertNotIn(instance.actor, json.dumps(failure))
            self.assertNotIn("ticket_authorization", json.dumps(failure))
        self.assertNotEqual(workers[0].requests[0], workers[1].requests[0])

    def test_unknown_body_is_never_copied_into_retry_diagnostics(self):
        run = Session(self.enterContext(TemporaryDirectory()), plan.ACTOR, 201)
        run.run(lambda payload: (400, "arbitrary-error-from-peer"), lambda: bool(run.waits))
        self.assertTrue(run.failure.is_file())
        raw = run.failure.read_bytes()
        observation = json.loads(raw)["work_observation"]
        self.assertEqual(observation["http_status"], 400)
        self.assertNotIn("error", observation)
        self.assertNotIn(b"arbitrary-error-from-peer", raw)
