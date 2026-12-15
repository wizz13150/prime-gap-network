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

    def test_acknowledged_answer_survives_without_replication(self):
        self.assertEqual(len(self.after), 1)


class SameBeacon(Cut):
    def setUp(self):
        # Two reproducible, independently signed openings of H76 place 3.
        with patch("compact_audit_worker.token_hex", return_value="11" * 32):
            super().setUp()

    def test_preferred_opening_reuses_the_valid_answer_at_the_same_beacon(self):
        from dataclasses import replace
        from open_gold_audits import open_audit
        from relay_open_audits import _digest
        self.assertTrue(self.send())
        old = self.b.open_audits
        opening, original = old.openings[self.key]
        signed, = AnswerKind(old).pieces()
        second = open_audit(opening.report, opening.beacon, opening.challenger,
                            f.sign, f.FakeCountProof(), nonce=f"{1:064x}")
        preferred = OpeningKind.encode(old.genesis, replace(second, place=opening.place))
        self.assertLess(_digest(preferred), _digest(original))
        old.stop()
        self.b = self.peer(f.AUDITOR)
        self.core.move(92)
        service = self.b.open_audits
        arrivals = OpeningKind(service)
        self.assertIs(arrivals.verify(preferred), True)
        arrivals.deliver(preferred)
        replies = AnswerKind(service)
        self.assertIs(replies.verify(signed), True)
        service.step()
        self.assertEqual(service.openings[self.key][1], preferred)
        self.assertEqual(replies.pieces(), [signed])


class DurableAnswers(Cut):
    def reboot_alone(self):
        self.b.open_audits.stop()
        self.b = self.peer(f.AUDITOR)
        self.core.move(92)
        return self.b.open_audits

    def test_isolated_reboot_does_not_need_owner_or_peer(self):
        self.assertTrue(self.send())
        wire = AnswerKind(self.b.open_audits).pieces()
        service = self.reboot_alone()
        service.step()
        self.assertEqual(AnswerKind(service).pieces(), wire)
        self.respond(self.b, f.AUDITOR, set())
        self.respond(self.b, f.OTHER, {self.key})
        self.assertIsNotNone(self.qualify(self.b, {self.key}))

    def test_failed_storage_does_not_ack_or_relay(self):
        import sqlite3
        from light_gateway import CoreObservationError
        with patch.object(sqlite3, 'connect', side_effect=sqlite3.OperationalError("disk unavailable")):
            with self.assertRaises(CoreObservationError):
                self.send()
        self.assertFalse(AnswerKind(self.b.open_audits).pieces())
        self.assertTrue(self.send())

    def test_reorg_no_replay_on_other_beacon(self):
        self.assertTrue(self.send())
        service = self.reboot_alone()
        self.core.chain[77] = "a3"*32
        service.step()
        self.assertEqual(AnswerKind(service).pieces(), [])
        del self.core.chain[77]
        self.core.move(93)
        service.step()
        self.assertEqual(len(AnswerKind(service).pieces()), 1)

    def test_settled_receipt_is_not_sent_again(self):
        self.assertTrue(self.send())
        service = self.reboot_alone()
        self.core.settled.add(self.key)
        service.step()
        self.assertEqual(AnswerKind(service).pieces(), [])

    def test_corrupt_bytes_cannot_be_announced(self):
        self.assertTrue(self.send())
        import sqlite3
        from contextlib import closing
        with closing(sqlite3.connect(self.pins[f.AUDITOR])) as db, db:
            db.execute("UPDATE open_audit_outbox SET answer = ?", (b"{}",))
        service = self.reboot_alone()
        service.step()
        self.assertFalse(AnswerKind(service).pieces())
        errors = service.stats["errors"]
        self.assertGreater(errors, 0)
        with patch.object(service, "_recover_answers", wraps=service._recover_answers) as replay:
            service.step()
            service.step()
            replay.assert_not_called()
        self.assertEqual(service.stats["errors"], errors)
        self.core.move(93)
        service.step()
        self.assertFalse(AnswerKind(service).pieces())
        self.assertGreater(service.stats["errors"], errors)

    def test_return_after_temporary_settlement_reuses_signed_bytes(self):
        self.assertTrue(self.send())
        wire = AnswerKind(self.b.open_audits).pieces()
        service = self.reboot_alone()
        self.core.settled.add(self.key)
        service.step()
        self.assertFalse(AnswerKind(service).pieces())
        self.core.settled.clear()
        self.core.move(93)
        service.step()
        self.assertEqual(AnswerKind(service).pieces(), wire)

    def test_retire_only_after_the_existing_depth(self):
        import sqlite3
        from contextlib import closing
        from relay_open_audits import SETTLE_DEPTH
        self.assertTrue(self.send())
        service = self.reboot_alone()
        self.core.settled.add(self.key)
        with closing(sqlite3.connect(self.pins[f.AUDITOR])) as db:
            for depth in (0, SETTLE_DEPTH - 1, SETTLE_DEPTH):
                self.core.move(92 + depth)
                service.step()
                self.assertEqual(db.execute("SELECT COUNT(*) FROM open_audit_outbox").fetchone()[0],
                                 int(depth < SETTLE_DEPTH))

    def test_branch_ack_between_depth_proof_and_retirement_survives(self):
        from concurrent.futures import ThreadPoolExecutor
        from dataclasses import replace
        from open_gold_audits import open_audit
        from relay_open_audits import SETTLE_DEPTH

        self.assertTrue(self.send())
        service = self.b.open_audits
        original = service.openings[self.key][0]
        self.core.settled.add(self.key)
        self.core.move(92)
        service.step()
        self.assertIn(self.key, service.gone)
        accepted = []

        def accept_new_branch():
            # The report stays in block 76, but the draw at 77 and the
            # branch where its settlement was observed are both replaced.
            self.core.chain[77] = "a3" * 32
            self.core.chain[92] = "b8" * 32
            self.core.settled.clear()
            self.core.move(93 + SETTLE_DEPTH)
            fresh = open_audit(original.report, self.core.at(77), original.challenger,
                               f.sign, f.FakeCountProof(), nonce="19" * 32)
            fresh = replace(fresh, place=original.place)
            self.assertEqual(fresh.subject, self.key)
            self.assertNotEqual(fresh.beacon, original.beacon)
            arrivals = OpeningKind(service)
            wire = arrivals.encode(service.genesis, fresh)
            self.assertIs(arrivals.verify(wire), True)
            arrivals.deliver(wire)
            self.respond(self.b, f.AUDITOR, {self.key})
            accepted.append(service.answers[self.key][f.AUDITOR][1])

        def try_arrival():
            if service._lock.acquire(blocking=False):
                try:
                    accept_new_branch()
                finally:
                    service._lock.release()

        gone = service._gone
        proved = False

        def after_proof(*args, **kwargs):
            nonlocal proved
            result = gone(*args, **kwargs)
            if result and not proved:
                proved = True
                # A writer serialized with the proof can run just after
                # retirement. Otherwise it wins the gap before deletion.
                with ThreadPoolExecutor(max_workers=1) as pool:
                    pool.submit(try_arrival).result()
            return result

        self.core.move(92 + SETTLE_DEPTH)
        with patch.object(service, "_gone", side_effect=after_proof):
            service.step()
        self.assertTrue(proved, "The original branch must reach the settlement depth")
        if not accepted:
            accept_new_branch()
        expected, = accepted
        live = AnswerKind(service).pieces()
        restarted = self.reboot_alone()
        self.core.move(94 + SETTLE_DEPTH)
        restarted.step()
        self.assertEqual((live, AnswerKind(restarted).pieces()), ([expected], [expected]))

    def test_retiring_old_branch_cannot_erase_a_new_acknowledgement(self):
        from concurrent.futures import ThreadPoolExecutor
        from relay_open_audits import SETTLE_DEPTH
        self.assertTrue(self.send())
        opening, wire = self.b.open_audits.openings[self.key]
        self.core.preview[opening.claim] = opening
        service = self.reboot_alone()
        self.core.settled.add(self.key)
        service.step()
        retire = service._retire_answers
        accepted = []

        def reappear():
            self.core.chain[92] = "b8" * 32
            self.core.settled.clear()
            self.core.move(93 + SETTLE_DEPTH)
            arrivals = OpeningKind(service)
            self.assertIs(arrivals.verify(wire), True)
            arrivals.deliver(wire)
            self.respond(self.b, f.OTHER, {self.key})
            accepted.append(service.answers[self.key][f.OTHER][1])

        def try_reappear():
            # Never wait for the caller's lock. A serialized writer gets its
            # turn immediately after retirement instead of inside the delete.
            if service._lock.acquire(blocking=False):
                try:
                    reappear()
                finally:
                    service._lock.release()

        def before_delete(subject):
            with ThreadPoolExecutor(max_workers=1) as worker:
                worker.submit(try_reappear).result()
            retire(subject)

        self.core.move(92 + SETTLE_DEPTH)
        with patch.object(service, "_retire_answers", side_effect=before_delete) as deletion:
            service.step()
            deletion.assert_called_once_with(self.key)
        if not accepted:
            reappear()
        fresh, = accepted
        restarted = self.reboot_alone()
        self.core.move(94 + SETTLE_DEPTH)
        restarted.step()
        self.assertIn(fresh, AnswerKind(restarted).pieces())

    def test_locked_database_does_not_authorise_ack(self):
        import sqlite3
        from contextlib import closing
        from light_gateway import CoreObservationError
        with closing(sqlite3.connect(self.pins[f.AUDITOR])) as db:
            db.execute("BEGIN IMMEDIATE")
            with self.assertRaises(CoreObservationError):
                self.send()
        self.assertEqual(AnswerKind(self.b.open_audits).pieces(), [])
        self.assertTrue(self.send())
        self.assertTrue(self.send())
        self.assertEqual(len(AnswerKind(self.b.open_audits).pieces()), 1)
