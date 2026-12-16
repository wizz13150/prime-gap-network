"""A71. A restart cannot discard the accepted answer or replace a live audit lease."""
from incident_audits_anciens import LegacyRelay, fx, worker


class ResumeAcceptedSlot(LegacyRelay):
    def test_before_and_after_the_last_computation(self):
        report = self.issue(71)
        for slot in (0, 1):
            self.offer_slot(report, slot)
        audit = self.miner()
        left, right = self.batch(audit)
        self.assertEqual([self.key(g) for g in (left, right)], [(report.request, 0), (report.request, 1)])
        self.assertTrue(audit.compute(left))
        accepted = self.offer_slot(report, 0)
        self.assertEqual(accepted["answer"], self.replies[0]["answer"])
        previous_worker = audit._lease_worker()
        self.now += 1
        self.restart()
        self.assertEqual(self.batch(self.miner(device="other")), ())
        resumed = self.miner()
        self.assertEqual(resumed._lease_worker(), previous_worker)
        [missing] = self.batch(resumed)
        self.assertEqual(self.key(missing), (report.request, 1))
        self.assertEqual(self.lease(missing), self.lease(right))
        self.assertEqual(self.offer_slot(report, 0), accepted)

        # Power loss after the second calculation has been saved but before the upload.
        scheduled = []
        self.assertTrue(resumed.compute(missing, submit=scheduled.append))
        self.assertEqual(len(scheduled), 1)
        [answer] = (resumed.cycle.outbox.root / "compact-audit-answers").glob("*.json")
        retained = worker.read_state(answer)["payload"]
        self.assertEqual((retained["id"], retained["lease"]), (missing.identity, missing.lease))
        scheduled.clear()
        self.now += 1
        self.restart()
        recovered = self.miner()
        [retry] = self.batch(recovered)
        self.assertEqual(self.lease(retry), self.lease(right))
        self.assertTrue(recovered.compute(retry))
        recovered.replay_pending_replies(lambda: False)
        self.assertEqual(self.calculated, [(report.request, 0), (report.request, 1)])
        self.assertEqual([r["lease"] for r in self.replies], [left.lease, right.lease])
        self.assertEqual(self.offer_slot(report, 0), accepted)
        self.assertEqual(self.replies[1]["answer"], retained["answer"])
        self.assertFalse(answer.exists())
        self.assertTrue(self.relay.reply(dict(head_hash=fx.TIP, **self.replies[1]))["staged"])
        self.assertEqual(self.offer_slot(report, 1)["answer"], retained["answer"])
        self.restart()
        self.assertEqual(self.batch(self.miner()), ())
