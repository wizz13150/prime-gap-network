"""AD0. Same refusal before and after a completed ticket, not a reconstruction of GPU1."""
import json
from tempfile import TemporaryDirectory
import unittest

from incident_gold_refus import Session, assignment, plan


class WaitingAfterProgress(unittest.TestCase):
    def test_same_refusal_is_announced_once_per_wait_after_real_progress(self):
        for code, reason, message in (
            (503, "core_observation_unavailable", "HTTP 503"),
            (403, "actor_or_round_not_assigned", "The Gold plan has no assignment for this wallet and round"),
        ):
            with self.subTest(code=code), TemporaryDirectory() as tmp:
                run = Session(tmp, plan.ACTOR, 0, count=2)
                announced = []

                def notify(text):
                    announced.append((text, len(run.waits)))
                    run.events.append(text)

                def answer(payload):
                    number = ((payload["round"] - plan.client.ROUTED_WORK_ROUND_START)
                              // plan.client.WORK_REQUEST_ROUNDS_PER_TICKET)
                    self.assertIn(number, (0, 1))
                    # Each episode lasts four outer retry waits. The client can retry internally.
                    if len(run.waits) < 4 * (number + 1):
                        return code, reason
                    return assignment(plan.GENESIS, number)

                run.miner.on_unassigned = notify
                run.run(answer, lambda: len(run.delivered) == 2)
                self.assertEqual(run.delivered, [(0, "0"), (1, "1")])
                self.assertEqual(json.loads(run.cursor.read_bytes())["round"], 2)
                self.assertEqual({e["work_observation"]["http_status"] for e in run.errors}, {code})
                self.assertEqual(len(run.waits), 8)
                self.assertEqual(run.waits[:4], run.waits[4:])
                self.assertEqual(run.events, [message, "computing", "computed"] * 2)
                self.assertEqual(announced[1][1] - announced[0][1], 4)
