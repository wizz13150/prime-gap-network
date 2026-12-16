"""F11. Retry only the interrupted returning draw after a receiver restart."""
from contextlib import closing
import sqlite3
import unittest
from unittest.mock import patch

from incident_audits_dialogue import Dialogue, OpeningKind, f, report, block
from open_gold_audits import open_audit
from relay_open_audits import _digest, report_wire


class TestReturningOpeningPreview(Dialogue):
    def restart(self):
        self.b.open_audits.stop()
        self.b = self.peer(f.AUDITOR)
        return self.b.open_audits

    def sign(self, height, nonce):
        r = report(height, chain=self.genesis)
        self.core.include(r, height)
        opening = open_audit(r, self.core.at(height + 1), f.CHALLENGER,
                             f.sign, f.FakeCountProof(), nonce=f"{nonce:064x}")
        return opening, OpeningKind.encode(self.genesis, opening)

    def offered(self):
        jobs = self.miner(self.b, f.AUDITOR).open_audit_round(self.core.head)
        return sorted(int(job.opening.subject, 16) for job in jobs)

    def returning(self, *, persistent, relocked=False):
        path = self.folder / "pair.sqlite"
        self.pins[f.AUDITOR] = path
        self.core.move(5)
        service = self.restart()
        (preferred, data), (prior, old) = sorted(
            [self.sign(2, 1), self.sign(2, 2)], key=lambda row: _digest(row[1]))
        other, second = self.sign(4, 3)
        for opening, encoded in ((prior, old), (other, second)):
            local = dict(report=report_wire(opening.report), opening=opening.opening,
                         beacon=opening.beacon, nonce=opening.nonce,
                         acknowledgement=opening.acknowledgement)
            self.assertTrue(service.miner_open(f.OWNER, local)["opened"])
            self.assertEqual(service.openings[opening.subject], (opening, encoded))

        # A -> B. The first draw moves and the second claim leaves the chain.
        self.core.orphans[other.beacon] = 5
        self.core.chain.update({h: block(h, "B") for h in range(3, 7)})
        self.core.move(6)
        service.step()
        self.assertFalse(service.openings)
        with closing(sqlite3.connect(path)) as db:
            query = "SELECT opening FROM open_audit_branches ORDER BY subject"
            self.assertEqual(db.execute(query).fetchall(), [(old,), (second,)])
            self.core.chain.clear()
            self.core.orphans.clear()
            head = self.core.move(7)
            service = self.restart()
            relay = OpeningKind(service)
            db.execute("BEGIN EXCLUSIVE")
            try:
                self.assertIs(relay.verify(data), True)
                relay.deliver(data)
                with closing(sqlite3.connect(service._opening_inbox)) as inbox:
                    self.assertEqual(inbox.execute("SELECT opening FROM pending").fetchall(), [(data,)])
                service.stop()
            finally:
                db.rollback()
            service = self.restart()
            calls = []
            rpc = self.core.call

            def unavailable(method, args):
                if method == "pgnpreviewearlyaudit" and len(args) == 6:
                    calls.append(args[3])
                    if args[0] == preferred.beacon and (persistent or calls.count(preferred.nonce) == 1):
                        raise TimeoutError("interrupted preview")
                return rpc(method, args)

            with patch.object(self.core, "call", unavailable), \
                 patch.object(service, "_returning_draws", wraps=service._returning_draws) as scan, \
                 patch.object(service, "_recover_answers", wraps=service._recover_answers) as replay:
                service.step()
                self.assertEqual(self.offered(), [4])
                self.assertEqual(db.execute(query).fetchall(), [(data,), (second,)])
                with closing(sqlite3.connect(service._opening_inbox)) as inbox:
                    self.assertEqual(inbox.execute("SELECT count(*) FROM pending").fetchone(), (0,))
                self.assertCountEqual(calls, [preferred.nonce, other.nonce])
                if relocked:
                    db.execute("BEGIN EXCLUSIVE")
                    try:
                        with patch.object(sqlite3, "connect", wraps=sqlite3.connect) as connections:
                            service.step()
                        self.assertEqual(connections.call_args_list[0].kwargs["timeout"], 0)
                        self.assertCountEqual(calls, [preferred.nonce, other.nonce])
                    finally:
                        db.rollback()
                service.step()
                second_jobs = self.offered()
                for _ in range(6):
                    service.step()
                self.assertEqual(head, self.core.head)
                self.assertEqual(second_jobs, [4] if persistent else [2, 4])
                self.assertEqual(self.offered(), second_jobs)
                self.assertEqual(scan.call_count, 1)
                self.assertEqual(replay.call_count, 3 if relocked else 2)
                self.assertEqual(tuple(replay.call_args.kwargs["returning"]),
                                 ((preferred.subject, preferred.beacon),))
                self.assertCountEqual(calls, [preferred.nonce, preferred.nonce, other.nonce])
                self.assertFalse(service.receipt_pieces)
            self.core.move(8)
            service.step()
            self.assertEqual(self.offered(), [2, 4])
            self.assertEqual(service.openings[prior.subject], (preferred, data))

    def test_returning_archive_retries_without_a_new_block(self):
        self.returning(persistent=False)

    def test_relocked_archive_retry_is_nonblocking_and_keeps_the_exact_key(self):
        self.returning(persistent=False, relocked=True)

    def test_persistent_failure_waits_after_one_retry_and_other_draw_keeps_working(self):
        self.returning(persistent=True)


if __name__ == "__main__":
    unittest.main()
