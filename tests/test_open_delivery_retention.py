"""AU. A relay acknowledgement releases only the exact signed slots, not pending work."""
from contextlib import closing
from dataclasses import replace
import sqlite3
from unittest.mock import patch

import test_audit_same_draw_recovery as base
import compact_audit_worker as worker
from light_work_client import WorkConnectionError


class Delivery(base.Dialogue):
    worker = base.SameDraw.worker

    def setUp(self):
        super().setUp()
        self.r = base.report(220)
        self.key = base.subject(self.r, False)
        self.core.move(77)
        self.send_batch(self.batch(self.a, [self.r], 76), self.b)
        self.start([self.r], 77)
        self.assertEqual(self.transfer(base.OpeningKind, self.a, self.b), 1)
        self.run = base.Mock(wraps=base.f.run_jobs)

    def setUpPending(self):
        miner, job = self.worker()
        queued = []
        self.assertTrue(miner.compute(job, submit=queued.append))
        self.db = miner.cycle.outbox.root / 'open-audit-answers.sqlite3'
        with closing(sqlite3.connect(self.db)) as db:
            self.original = db.execute('SELECT draw FROM slots LIMIT 1').fetchone()[0]
        self.assertEqual(self.run.call_count, 2)
        return miner, job, queued[0]

    def original_slots(self):
        with closing(sqlite3.connect(self.db)) as db:
            return [r[0] for r in db.execute('SELECT slot FROM slots WHERE draw=? ORDER BY slot', (self.original,))]

    @staticmethod
    def another(job, target):
        return replace(job, work=dict(job.work, target_numerator=str(target)))

    def test_disconnect_and_interruption_survive_more_than_the_real_window(self):
        miner, job, send = self.setUpPending()
        with patch.object(self.b, "exchange_open_audit", side_effect=WorkConnectionError("offline")):
            self.assertFalse(send())
        # Advance the actual SQLite insertion sequence without running 8,192
        # unrelated native computations or changing the production capacity.
        with closing(sqlite3.connect(self.db)) as db, db:
            db.executemany("INSERT INTO slots VALUES (?,0,?)",
                           ((i.to_bytes(32, 'big'), b"other") for i in range(worker.OPEN_ANSWER_SLOTS)))
        self.assertTrue(miner.compute(self.another(job, 56), submit=lambda cb: None))
        self.assertEqual(self.run.call_count, 4)
        self.assertEqual(self.original_slots(), [0, 1])
        del miner, send
        restarted, offered = self.worker()
        self.assertTrue(restarted.compute(offered))
        self.assertEqual(self.run.call_count, 4)
        self.assertEqual(len(base.AnswerKind(self.b.open_audits).pieces()), 1)

    def test_only_confirmed_responses_age_out(self):
        miner, job, send = self.setUpPending()
        with patch.object(worker, 'OPEN_ANSWER_SLOTS', 2):
            with patch.object(miner, '_open_audit_exchange', return_value=dict(accepted=True, request='ee'*32)):
                self.assertFalse(send())
            with patch.object(miner, '_open_audit_exchange', return_value=dict(accepted=False, request=self.key)):
                self.assertFalse(send())
            with patch.object(miner, '_open_audit_exchange', return_value=dict(accepted=True, request=self.key)):
                self.assertTrue(miner.compute(self.another(job, 56)))
                self.assertEqual(self.original_slots(), [0, 1])
                self.assertTrue(send())
                self.assertTrue(send())
                self.assertEqual(self.original_slots(), [0, 1])
                self.assertTrue(miner.compute(self.another(job, 57)))
                self.assertEqual(self.original_slots(), [])

    def test_late_ack_cannot_release_another_payload_for_the_same_draw(self):
        miner, job, send = self.setUpPending()
        with patch.object(worker, 'OPEN_ANSWER_SLOTS', 2):
            with closing(sqlite3.connect(self.db)) as db, db:
                db.execute("UPDATE slots SET payload=? WHERE draw=? AND slot=1", (b'changed', self.original))
            with patch.object(miner, '_open_audit_exchange', return_value=dict(accepted=True, request=self.key)):
                self.assertTrue(send())
                self.assertTrue(miner.compute(self.another(job, 56)))
            self.assertIn(1, self.original_slots())

    def test_ack_from_earlier_assignment_cannot_release_identical_pending_answers(self):
        miner, job, first = self.setUpPending()
        queued = []
        self.assertTrue(miner.compute(job, submit=queued.append))
        self.assertEqual(self.run.call_count, 2)
        with patch.object(worker, 'OPEN_ANSWER_SLOTS', 2):
            with patch.object(miner, '_open_audit_exchange', return_value=dict(accepted=True, request=self.key)):
                self.assertTrue(first())
                self.assertTrue(miner.compute(self.another(job, 56)))
                self.assertEqual(self.original_slots(), [0, 1])
                self.assertTrue(queued[0]())
                self.assertTrue(miner.compute(self.another(job, 57)))
                self.assertEqual(self.original_slots(), [])
