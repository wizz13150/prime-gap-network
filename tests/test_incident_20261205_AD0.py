"""AD0 — Séquence observable uniquement. La cause de l'arrêt historique est inconnue."""
import json
from tempfile import TemporaryDirectory
import unittest

from incident_gold_refus import Session, assignment, plan


class RetryAfterSuccess(unittest.TestCase):
    def test_old_503_covering_first_ticket_does_not_hide_the_reason_for_the_next_wait(self):
        run = Session(self.enterContext(TemporaryDirectory()), plan.ACTOR, 0, count=2)

        def answer(payload):
            number = (payload["round"] - plan.client.ROUTED_WORK_ROUND_START) // plan.client.WORK_REQUEST_ROUNDS_PER_TICKET
            if number == 0:
                return (503, "core_observation_unavailable") if not run.waits else assignment(plan.GENESIS, 0)
            if len(run.waits) < 5:
                return 403, "actor_or_round_not_assigned"
            return assignment(plan.GENESIS, 1)

        run.run(answer, lambda: len(run.delivered) == 2)
        self.assertEqual(run.errors[0]["work_observation"]["http_status"], 503)
        self.assertEqual(run.delivered, [(0, "0"), (1, "1")])
        self.assertEqual(run.events.count("computed"), 2)
        self.assertEqual(run.events.count("computing"), 2)
        reason = "The Gold plan has no assignment for this wallet and round"
        self.assertLess(run.events.index("computed"), run.events.index(reason))
        self.assertLess(run.events.index(reason), run.events.index("computing", run.events.index(reason)))
        self.assertEqual(json.loads(run.cursor.read_bytes())["round"], 2)
