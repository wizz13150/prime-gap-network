"""A18 — Le dernier bail avant inclusion s'arrête à la limite du rapport."""
from contextlib import closing
import sqlite3

import test_compact_audit_take as fx


class LastSecond(fx.RelayTest):
    def answer(self, assignment):
        return self.relay.reply(dict(head_hash=fx.TIP, id=assignment["id"], answer=fx.SIGNATURE,
                                     signature=fx.SIGNATURE, lease=assignment["lease"]))

    def deadline(self):
        with closing(sqlite3.connect(self.database)) as db:
            return db.execute("SELECT audit_deadline, audit_relaunch FROM challenges "
                              "WHERE chain=? AND request=?", (fx.GENESIS, fx.REQUEST)).fetchone()

    def test_last_slot_does_not_extend_the_report_or_discard_first_answer(self):
        deadline, relaunch = self.deadline()
        self.assertIsNone(relaunch)
        self.native_actors.append(fx.AUDITOR)
        first = self.job(0, early=True, open_slot=True)
        last = self.job(1, early=True, open_slot=True)
        self.now = deadline - 2
        self.offer(first)
        self.offer(last)
        [taken] = self.take(fx.OTHER, paired=True)["assignments"]
        self.assertEqual(taken["job"], first)
        self.assertTrue(self.answer(taken)["staged"])

        self.now = deadline - 1
        [final] = self.take(fx.AUDITOR, worker=fx.SECOND_WORKER, paired=True)["assignments"]
        self.assertEqual(final["job"], last)
        self.assertEqual(final["expires_at"], deadline)
        self.now = deadline
        with self.assertRaises(fx.compact_audit_relay.InvalidScope):
            self.answer(final)
        self.assertEqual(self.take(fx.AUDITOR, paired=True)["assignments"], [])
        self.assertEqual(self.offer(first)["answer"], fx.SIGNATURE)
        self.assertIsNone(self.offer(last)["answer"])
        self.assertEqual(self.deadline(), (deadline, None))
