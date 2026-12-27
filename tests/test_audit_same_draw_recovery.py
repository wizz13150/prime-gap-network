"""AU. Count native slot executions across the cut before the relay's E05 acknowledgement."""
from contextlib import closing
from dataclasses import replace
import sqlite3
from unittest.mock import Mock, patch

from incident_audits_dialogue import AnswerKind, Dialogue, OpeningKind, f, report, subject
from compact_audit_worker import OPEN_SETTLED_KEEP_DEPTH, compact_report_path
from light_work_client import WorkConnectionError
from open_gold_audits import open_audit


class SameDraw(Dialogue):
    def setUp(self):
        super().setUp()
        self.r = report(220)
        self.key = subject(self.r, False)
        self.core.move(77)
        self.send_batch(self.batch(self.a, [self.r], 76), self.b)
        self.start([self.r], 77)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 1)
        self.run = Mock(wraps=f.run_jobs)

    def worker(self, actor=f.AUDITOR):
        miner = self.miner(self.b, actor)
        miner.run_jobs = self.run
        # desktop_light_worker.local_verify takes the message before the signature.
        miner.verify = lambda owner, message, signature: f.verify(owner, signature, message)
        job, = miner.open_audit_round(self.core.head)
        self.assertEqual(job.opening.subject, self.key)
        return miner, job

    def test_restart_before_send_reuses_both_slots_and_qualifies_once(self):
        miner, job = self.worker()
        lost = []
        self.assertTrue(miner.compute(job, submit=lost.append))
        self.assertEqual(self.run.call_count, 2)
        self.assertFalse(AnswerKind(self.b.open_audits).pieces())
        del lost, miner
        self.b.open_audits.stop()
        self.b = self.peer(f.AUDITOR)
        self.core.move(92)
        self.transfer(OpeningKind, self.a, self.b)
        miner, again = self.worker()
        self.assertEqual(again.opening.seed, job.opening.seed)
        self.assertTrue(miner.compute(again))
        self.assertEqual(self.run.call_count, 2)
        self.assertEqual(len(AnswerKind(self.b.open_audits).pieces()), 1)
        self.assertIsNone(self.qualify(self.b, set()))
        other, assignment = self.worker(f.OTHER)
        other.cycle.outbox.root = miner.cycle.outbox.root
        self.assertTrue(other.compute(assignment))
        self.assertEqual(self.run.call_count, 4)
        self.assertIsNotNone(self.qualify(self.b, {self.key}))
        self.core.settled.add(self.key)
        self.core.move(93)
        self.assertFalse(miner.open_audit_round(self.core.head))
        self.assertIsNone(self.b.open_audits.collect())

    def test_repeated_delivery_failure_does_not_repeat_the_calculation(self):
        miner, job = self.worker()
        for _ in range(2):
            with patch.object(self.b, "exchange_open_audit", side_effect=WorkConnectionError("offline")):
                self.assertFalse(miner.compute(job))
            self.assertFalse(AnswerKind(self.b.open_audits).pieces())
            job, = miner.open_audit_round(self.core.head)
        self.assertTrue(miner.compute(job))
        self.assertEqual(self.run.call_count, 2)
        self.assertEqual(miner.cycle.computations, 1)

    def test_interruption_between_slots_resumes_at_the_second_slot(self):
        miner, job = self.worker()

        def interrupted(rows):
            if self.run.called:
                raise WorkConnectionError("stopped between slots")
            return self.run(rows)

        miner.run_jobs = interrupted
        self.assertFalse(miner.compute(job))
        self.assertEqual(self.run.call_count, 1)
        self.assertFalse(AnswerKind(self.b.open_audits).pieces())
        restarted, job = self.worker()
        self.assertTrue(restarted.compute(job))
        self.assertEqual(self.run.call_count, 2)
        self.assertEqual(len(AnswerKind(self.b.open_audits).pieces()), 1)

    def test_different_beacon_or_work_requires_its_own_calculation(self):
        miner, job = self.worker()
        waiting = []
        self.assertTrue(miner.compute(job, submit=waiting.append))
        changed = replace(job, work=dict(job.work, target_numerator="56"))
        self.assertTrue(miner.compute(changed, submit=waiting.append))
        self.assertEqual(self.run.call_count, 4)
        self.core.chain[77] = "a3" * 32
        self.core.move(78)
        for peer in (self.a, self.b):
            peer.open_audits.step()
        self.owner.open_audit_round(self.core.head)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 1)
        restarted, changed = self.worker()
        self.assertNotEqual(job.opening.seed, changed.opening.seed)
        self.assertTrue(restarted.compute(changed))
        self.assertEqual(self.run.call_count, 6)
        self.assertEqual(len(AnswerKind(self.b.open_audits).pieces()), 1)

    def test_replacement_opening_preserves_the_draw_but_another_subject_does_not(self):
        miner, job = self.worker()
        waiting = []
        self.assertTrue(miner.compute(job, submit=waiting.append))
        reopened = open_audit(self.r, job.opening.beacon, job.opening.challenger,
                              f.sign, f.FakeCountProof(), nonce="12" * 32)
        member = replace(reopened, place=job.opening.place)
        self.assertEqual(member.subject, self.key)
        self.assertTrue(miner.compute(replace(job, opening=member), submit=waiting.append))
        self.assertEqual(self.run.call_count, 2)
        self.assertEqual(reopened.seed, member.seed)
        self.assertNotEqual(reopened.subject, self.key)
        self.assertTrue(miner.compute(replace(job, opening=reopened), submit=waiting.append))
        self.assertEqual(self.run.call_count, 4)
        self.assertFalse(AnswerKind(self.b.open_audits).pieces())

    def test_payload_associated_with_the_wrong_work_is_recomputed(self):
        miner, job = self.worker()
        other = replace(job, work=dict(job.work, target_numerator="56"))
        for task in (job, other):
            self.assertTrue(miner.compute(task, submit=lambda send: None))
        path = miner.cycle.outbox.root / "open-audit-answers.sqlite3"
        with closing(sqlite3.connect(path)) as db, db:
            first, second = db.execute("SELECT draw,payload FROM slots WHERE slot=0 ORDER BY rowid")
            self.assertNotEqual(first[0], second[0])
            db.execute("UPDATE slots SET payload=? WHERE draw=? AND slot=0", (first[1],second[0]))
        restarted, _ = self.worker()
        self.assertTrue(restarted.compute(other, submit=lambda send: None))
        self.assertEqual(self.run.call_count, 5)
        self.assertEqual(self.run.call_args_list[2], self.run.call_args_list[-1])

    def test_valid_signature_for_the_other_slot_is_not_replayed(self):
        miner, job = self.worker()
        self.assertTrue(miner.compute(job, submit=lambda send: None))
        path = miner.cycle.outbox.root / "open-audit-answers.sqlite3"
        with closing(sqlite3.connect(path)) as db, db:
            db.execute("UPDATE slots SET payload=(SELECT payload FROM slots WHERE slot=0) WHERE slot=1")
        restarted, job = self.worker()
        self.assertTrue(restarted.compute(job))
        self.assertEqual(self.run.call_count, 3)
        self.assertEqual(self.run.call_args_list[1], self.run.call_args_list[2])

    def test_local_cache_unavailable_still_delivers_and_waits_for_the_relay(self):
        miner, job = self.worker()
        pending = []
        with patch.object(sqlite3, "connect", side_effect=sqlite3.OperationalError("disk unavailable")):
            self.assertTrue(miner.compute(job, submit=pending.append))
        self.assertFalse(AnswerKind(self.b.open_audits).pieces())
        self.assertTrue(pending[0]())
        self.assertEqual(self.run.call_count, 2)

    def test_inclusion_survives_restart_then_retires_with_the_confirmed_report(self):
        opening = self.a.open_audits.openings[self.key][0]
        block, position, siblings = opening.place
        included = dict(block=block, position=position, path=list(siblings), height=76,
                        commitment=self.core.roots[block], parent=self.core.at(75), anchor=block,
                        owner=self.r.owner, range=str(self.r.range_number), round=self.r.round_index,
                        count_root=self.r.count_root, scientific_root=self.r.scientific_root,
                        seed=dict(block=opening.beacon, material=opening.seed))
        self.a.observe_compact_report = Mock(return_value=dict(inclusion=included, head_height=77))
        path = compact_report_path(self.owner.cycle.outbox.root, self.r.request)
        original = path.read_bytes()
        self.assertEqual(len(list(self.owner._inspect(self.core.head, rebind=True))), 1)
        marker = path.with_suffix(".inclusion")
        self.assertTrue(marker.exists())
        owner = self.miner(self.a, f.OWNER)
        self.assertEqual(owner._retained_inclusion(path, self.r)["inclusion"], included)
        self.finish({self.key})
        paid = self.core.height
        for depth in (OPEN_SETTLED_KEEP_DEPTH - 1, OPEN_SETTLED_KEEP_DEPTH):
            head = self.core.move(paid + depth)
            self.a.observe_compact_report.return_value = dict(
                head_hash=head, head_height=self.core.height,
                inclusion=dict(included, settlement=dict(block=self.core.at(paid), height=paid)))
            self.assertFalse(list(owner._inspect(head, rebind=True)))
            self.assertEqual(path.exists(), depth < OPEN_SETTLED_KEEP_DEPTH)
            self.assertEqual(marker.exists(), path.exists())
            self.assertFalse(self.miner(self.b, f.AUDITOR).open_audit_round(head))
        self.assertEqual(path.with_suffix(".json.settled").read_bytes(), original)
