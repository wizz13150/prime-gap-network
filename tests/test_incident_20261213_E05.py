"""H76 place 3. Controlled cuts distinguish a sent result from a receipt."""
import unittest
from unittest.mock import patch
from incident_audits_dialogue import (Dialogue, OpeningKind, AnswerKind, f, report, subject)
from light_work_client import WorkConnectionError


class Cut(Dialogue):
    def setUp(self):
        super().setUp()
        r = report(220)
        self.core.move(77)
        piece = self.batch(self.a, [report(2), report(3), r], 76, winner=report(1))
        self.send_batch(piece, self.b)
        self.assertEqual(self.b.batches.report_place(r.request, r.owner, 77)["position"], 3)
        self.start([r], 77)
        self.key = subject(r, False)
        self.transfer(OpeningKind, self.a, self.b)
        miner = self.miner(self.b, f.AUDITOR)
        job, = miner.open_audit_round(self.core.head)
        self.assertEqual(len(sum(job.opening.partitions, ())), 8)
        queue = []
        self.assertTrue(miner.compute(job, submit=queue.append))
        self.assertEqual(miner.cycle.computations, 1)
        self.assertFalse(AnswerKind(self.b.open_audits).pieces())
        self.send, = queue
        self.miner_b = miner

    def restart(self):
        self.b.open_audits.stop()
        self.b = self.peer(f.AUDITOR)
        self.core.move(92)
        self.transfer(OpeningKind, self.a, self.b)


class AnswerRestart(Cut):
    def test_interruption_after_computation_can_recompute_without_false_ack(self):
        del self.send
        self.restart()
        self.finish({self.key})

    def test_disconnect_after_send_reannounce_without_recomputing(self):
        transmit = self.b.exchange_open_audit

        def lost(*args):
            transmit(*args)
            raise WorkConnectionError("ack lost")

        with patch.object(self.b, "exchange_open_audit", side_effect=lost):
            self.assertFalse(self.send())
        self.assertEqual(self.transfer(AnswerKind, self.b, self.a), 1)
        self.restart()
        self.assertEqual(self.transfer(AnswerKind, self.a, self.b), 1)
        self.respond(self.b, f.AUDITOR, set())
        self.respond(self.b, f.OTHER, {self.key})
        self.assertIsNotNone(self.qualify(self.b, {self.key}))

    def test_restart_before_assembly_from_two_delivered_answers(self):
        self.assertTrue(self.send())
        self.respond(self.b, f.OTHER, {self.key})
        self.assertEqual(self.transfer(AnswerKind, self.b, self.a), 2)
        self.restart()
        self.assertEqual(self.transfer(AnswerKind, self.a, self.b), 2)
        self.assertIsNotNone(self.qualify(self.b, {self.key}))
        self.assertIsNotNone(self.qualify(self.a, {self.key}))
        self.assertEqual(self.a.open_audits.receipt_pieces, self.b.open_audits.receipt_pieces)


class NoReplica(Cut):
    def setUp(self):
        super().setUp()
        self.assertTrue(self.send())
        self.assertEqual(len(AnswerKind(self.b.open_audits).pieces()), 1)
        self.restart()
        self.after = list(AnswerKind(self.b.open_audits).pieces())

    @unittest.expectedFailure
    def test_defaut_ouvert_acknowledged_answer_lost_before_replication(self):
        self.assertEqual(len(self.after), 1)
