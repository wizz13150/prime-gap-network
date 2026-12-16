"""C02 follow-up: restart with a full opening queue and two already accepted answers."""
from contextlib import closing
import sqlite3

from incident_audits_dialogue import Dialogue, f, report, OpeningKind
from open_gold_audits import open_audit, answer
from relay_open_audits import AnswerKind, MAX_OPEN_AUDITS, SETTLE_DEPTH, _digest, report_wire
import test_incident_20261210_C02 as incident


class SignedOpeningPriority(Dialogue):
    genesis = incident.InstallerExit.genesis

    def opening(self, height, nonce):
        row = report(height, chain=self.genesis)
        self.core.include(row, height)
        return open_audit(row, self.core.at(height + 1), f.CHALLENGER, f.sign, f.FakeCountProof(),
                          nonce=f'{nonce:064x}')

    def deliver(self, opening):
        arrivals = OpeningKind(self.b.open_audits)
        encoded = arrivals.encode(self.genesis, opening)
        self.assertIs(arrivals.verify(encoded), True)
        arrivals.deliver(encoded)

    def wire(self, opening):
        return OpeningKind.encode(self.genesis, opening)

    def complete(self, opening):
        service = self.b.open_audits
        opened = service.miner_open(f.OWNER,
            dict(report=report_wire(opening.report), opening=opening.opening, beacon=opening.beacon,
                 nonce=opening.nonce, acknowledgement=opening.acknowledgement))
        self.assertEqual(opened, dict(request=opening.subject, opened=True))
        self.assertEqual(service.openings[opening.subject][1], self.wire(opening))
        for actor in (f.AUDITOR, f.OTHER):
            pair = answer(opening, actor, f.COUNTS.__getitem__, f.sign)
            wire = [{k: row[k] for k in ('slot', 'counts', 'signature')} for row in pair]
            self.assertTrue(service.miner_answers(actor, opening.subject, wire)['accepted'])
        self.signed = [piece for _,piece in service.answers[opening.subject].values()]
        self.assertEqual(len(self.signed), 2)
        self.assertFalse(service.receipt_pieces)
        self.core.preview[opening.claim] = opening

    def restart(self):
        self.b.open_audits.stop()
        self.b = self.peer(f.AUDITOR)
        return self.b.open_audits

    def assert_qualified(self, service, opening):
        self.assertTrue(opening.subject in service.openings, "The answered subject was blocked at capacity")
        self.assertCountEqual(AnswerKind(service).pieces(), self.signed)
        self.assertEqual(service.openings[opening.subject][1], self.wire(opening))
        self.assertEqual(list(service.receipt_pieces), [opening.subject])
        self.assertEqual(len(self.core.checked), 1)
        self.assertEqual(service.collect().count(next(iter(self.core.checked))), 1)

    def test_completed_subject_at_real_capacity_replays_before_unanswered_ones(self):
        self.core.move(259)
        unclaimed = [self.opening(h, h) for h in range(2, 258)]
        self.assertEqual(len(unclaimed), MAX_OPEN_AUDITS)
        for opening in unclaimed:
            self.deliver(opening)
        completed = self.opening(258, 258)
        self.complete(completed)
        service = self.restart()
        for height in (260, 261):
            self.core.move(height)
            service.step()
        self.assertEqual(len(service.openings), MAX_OPEN_AUDITS)
        self.assert_qualified(service, completed)

        # The displaced opening has not disappeared. A depth-confirmed settlement frees its place.
        waiting, = {o.subject for o in unclaimed} - service.openings.keys()
        self.core.settled.add(completed.subject)
        for height in (262, 262 + SETTLE_DEPTH - 1, 262 + SETTLE_DEPTH, 263 + SETTLE_DEPTH):
            self.core.move(height)
            service.step()
            self.assertIsNone(service.collect())
        self.assertIn(waiting, service.openings)
        self.assertEqual(set(service.openings), {o.subject for o in unclaimed})
        with closing(sqlite3.connect(self.pins[f.AUDITOR])) as db:
            self.assertEqual(db.execute("SELECT COUNT(*) FROM open_audit_openings").fetchone()[0],
                             MAX_OPEN_AUDITS)
            self.assertEqual(db.execute("SELECT COUNT(*) FROM open_audit_outbox").fetchone()[0], 0)

    def test_preferred_nonce_precedes_both_saved_answers_for_the_same_beacon(self):
        self.core.move(4)
        preferred, former = sorted((self.opening(2, 1), self.opening(2, 2)),
                                    key=lambda item: _digest(self.wire(item)))
        self.assertEqual(preferred.subject, former.subject)
        self.assertEqual(preferred.beacon, former.beacon)
        self.assertNotEqual(preferred.nonce, former.nonce)
        self.complete(former)
        self.deliver(preferred)
        self.assertEqual(self.b.open_audits.openings[former.subject][1], self.wire(preferred))
        self.core.preview[preferred.claim] = preferred
        service = self.restart()
        self.core.move(5)
        service.step()
        self.assert_qualified(service, preferred)

    def test_returning_answered_draw_only_displaces_an_unassigned_disk_opening(self):
        self.core.move(259)
        for height in range(2, 258):
            self.deliver(self.opening(height, height))
        completed = self.opening(258, 258)
        self.complete(completed)
        service = self.restart()
        self.core.chain[259] = '91'*32
        self.core.move(260)
        service.step()
        self.assertEqual(len(service.openings), MAX_OPEN_AUDITS)
        self.assertNotIn(completed.subject, service.openings)
        self.assertFalse(AnswerKind(service).pieces())
        self.assertFalse(service.receipt_pieces)
        initial = set(service.openings)
        offered = service.miner_work(f.AUDITOR, [])['answer']
        self.assertTrue(offered)
        assigned = {job['opening']['request'] for job in offered}
        del self.core.chain[259]
        self.core.move(261)
        service.step()
        self.assert_qualified(service, completed)
        self.assertEqual(len(service.openings), MAX_OPEN_AUDITS)
        self.assertTrue(assigned.issubset(service.openings))
        waiting, = initial - service.openings.keys()
        with closing(sqlite3.connect(self.pins[f.AUDITOR])) as db:
            signed, = db.execute("SELECT opening FROM open_audit_openings WHERE subject=?", (waiting,)).fetchone()
            self.assertTrue(signed)
        self.core.settled.add(completed.subject)
        for height in (262, 262 + SETTLE_DEPTH, 263 + SETTLE_DEPTH):
            self.core.move(height)
            service.step()
        self.assertEqual(set(service.openings), initial)
        self.assertEqual(service.openings[waiting][1], signed)

    def test_relay_duplicate_before_the_first_step_cannot_erase_the_preferred_nonce(self):
        self.core.move(4)
        preferred, former = sorted((self.opening(2, 1), self.opening(2, 2)),
                                    key=lambda item: _digest(self.wire(item)))
        self.complete(former)
        self.deliver(preferred)
        self.core.preview[preferred.claim] = preferred
        service = self.restart()
        self.core.move(5)
        self.deliver(former)
        service.step()
        self.assert_qualified(service, preferred)
        with closing(sqlite3.connect(self.pins[f.AUDITOR])) as db:
            signed, = db.execute("SELECT opening FROM open_audit_openings WHERE subject=?",
                                 (preferred.subject,)).fetchone()
            self.assertEqual(signed, self.wire(preferred))

    def test_complete_legacy_outbox_beats_partial_draws_even_without_an_opening_row(self):
        self.core.move(259)
        for height in range(2, 258):
            opening = self.opening(height, height)
            self.deliver(opening)
            pair = answer(opening, f.AUDITOR, f.COUNTS.__getitem__, f.sign)
            wire = [{k: row[k] for k in ('slot', 'counts', 'signature')} for row in pair]
            self.assertTrue(self.b.open_audits.miner_answers(f.AUDITOR, opening.subject, wire)['accepted'])
        completed = self.opening(258, 258)
        self.complete(completed)
        # Reproduce an earlier E05 journal with only the signed answer rows for this draw.
        with closing(sqlite3.connect(self.pins[f.AUDITOR])) as db, db:
            db.execute("DELETE FROM open_audit_openings WHERE subject=?", (completed.subject,))
        service = self.restart()
        self.core.move(260)
        service.step()
        self.assertEqual(len(service.openings), MAX_OPEN_AUDITS)
        self.assertEqual(len(service.answers.get(completed.subject, {})), 2)
        self.assertEqual(list(service.receipt_pieces), [completed.subject])
        self.assertEqual(len(self.core.checked), 1)

    def test_a_returning_branch_never_displaces_assigned_work(self):
        self.core.move(259)
        for height in range(2, 258):
            self.deliver(self.opening(height, height))
        completed = self.opening(258, 258)
        self.complete(completed)
        service = self.restart()
        self.core.chain[259] = '91'*32
        self.core.move(260)
        service.step()
        assigned = set()
        for _ in range(MAX_OPEN_AUDITS):
            assigned.update(job['opening']['request'] for job in service.miner_work(f.AUDITOR, [])['answer'])
        self.assertEqual(len(assigned), MAX_OPEN_AUDITS)
        del self.core.chain[259]
        self.core.move(261)
        service.step()
        self.assertEqual(set(service.openings), assigned)
        self.assertFalse(service.receipt_pieces)
        self.core.settled.add(min(assigned))
        for height in (262, 262 + SETTLE_DEPTH, 263 + SETTLE_DEPTH):
            self.core.move(height)
            service.step()
        self.assert_qualified(service, completed)
        self.assertEqual(set(service.openings), (assigned - self.core.settled) | {completed.subject})
