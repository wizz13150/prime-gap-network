"""A89E. Negative synthetic witnesses only. No H80 opening or original signature is replayed here."""
from contextlib import closing
import sqlite3

from incident_audits_anciens import LegacyRelay, early, fx, sign
from gold_audit_proof import EarlyGoldAudit
from light_gateway import InvalidScope
from planned_work_gateway import PlannedWorkGateway
from test_relay_open_audits import FakeCountProof


class IncompleteEvidence(LegacyRelay):
    numbers = (269, 275, 277, 283, 287, 299)

    def saved(self, report):
        key = report.chain, report.request
        with closing(sqlite3.connect(self.database)) as db:
            challenge = db.execute("""SELECT head, owner, challenger, nonce, report, pledge,
                                      audit_deadline, audit_relaunch, receipt, verified_auditors
                                      FROM challenges WHERE chain=? AND request=?""", key).fetchone()
            results = db.execute("""SELECT id, job, owner_signature, answer FROM compact_gold_audit_slots
                                    WHERE genesis=? AND request_id=? ORDER BY id""", key).fetchall()
        return challenge, results

    def incomplete(self, count):
        self.head["head_height"] = 80
        for number in self.numbers:
            with self.subTest(ticket=number, signed_slots=count):
                # Both hypotheses for each ticket. No inferred historical attribution.
                report = self.issue(number - 1)
                row = self.rows[report.request]
                opened = EarlyGoldAudit.from_opening(report, row["pledge"], row["opening"],
                                                      lambda actor, msg, sig: sig == sign(actor, msg))
                for slot in (0, 1):
                    self.offer_slot(report, slot)
                audit = self.miner()
                first, missing = self.batch(audit)
                self.assertEqual(self.key(first), (report.request, 0))
                self.assertEqual(self.key(missing), (report.request, 1))
                answers = []
                if count:
                    self.assertTrue(audit.compute(first))
                    answers.append(dict(actor=report.owner, signature=self.replies[-1]["answer"]))
                before = self.saved(report)
                self.assertEqual(sum(a[-1] is not None for a in before[1]), count)
                self.assertEqual(before[0][4], report.identity[::-1].hex())
                self.assertEqual(before[0][-3:], (None, None, None))
                deadline = self.store.ticket_deadline(report.chain, report.request)
                self.assertEqual(missing.expires_at, deadline)
                self.now = deadline
                self.restart()
                prior = list(self.calculated)
                resumed = self.miner()
                self.assertFalse(resumed.compute(missing))
                self.assertFalse(self.batch(resumed))
                self.assertEqual(self.calculated, prior)
                # The gateway must reject an incomplete proof before asking for native acceptance.
                opening = FakeCountProof().open(i for group in opened.partitions for i in group)
                early_proof = dict(request_id=report.request, report_id=report.identity[::-1].hex(),
                                   claim=report.claim(sign(report.owner, report.challenge(fx.SEED))),
                                   opening=opening.hex(), answers=answers)
                self.gateway.archive_free_gold = True
                self.gateway.early_audit_challenges = early.EarlyGoldChallengeBroker(
                    self.store, fx.OTHER, sign, lambda actor, sig, msg: sig == sign(actor, msg),
                    lambda scope, head: self.fail("Incomplete proof reached settlement"))
                with self.assertRaisesRegex(InvalidScope, "complete early Gold audit"):
                    PlannedWorkGateway.stage_compact_receipts(
                        self.gateway, dict(head_hash=fx.TIP, early_audit=early_proof))
                self.restart()
                self.assertEqual(self.saved(report), before)
                self.assertEqual(self.store.ready_receipts(report.chain), [])
                self.assertIsNone(self.gateway.early_audit_challenges.collect(self.head, None, 1_000_000))

    def test_expired_without_answers(self):
        self.incomplete(0)

    def test_expired_with_one_answer(self):
        self.incomplete(1)

    def test_signed_reply_in_flight_at_expiry_cannot_complete_the_missing_slot(self):
        from compact_audit_dialogue import dialogue_challenge
        from compact_audit_worker import read_state

        report = self.issue(275 - 1)
        for slot in (0, 1):
            self.offer_slot(report, slot)
        audit = self.miner()
        left, right = self.batch(audit)
        self.assertTrue(audit.compute(left))
        delayed = []
        self.assertTrue(audit.compute(right, submit=delayed.append))
        self.assertEqual(len(delayed), 1)
        [path] = (audit.cycle.outbox.root / "compact-audit-answers").glob("*.json")
        answer = read_state(path)["payload"]
        original = path.read_bytes()
        signed = sign(report.owner, dialogue_challenge(report.chain, fx.SEED, report.owner, "reply", answer))
        before = self.saved(report)
        self.now = right.expires_at
        self.restart()
        with self.assertRaisesRegex(InvalidScope, "lease expired"):
            self.relay.reply(dict(head_hash=fx.TIP, signature=signed, **answer))
        self.miner().replay_pending_replies(lambda: False)
        self.assertFalse(path.exists())
        self.assertEqual(path.with_name(f"{path.name}.expired-{self.now}").read_bytes(), original)
        self.assertEqual(self.saved(report), before)
        self.assertEqual(self.store.ready_receipts(report.chain), [])
        self.assertEqual(self.calculated, [(report.request, 0), (report.request, 1)])
        self.assertEqual(len(self.replies), 1)
