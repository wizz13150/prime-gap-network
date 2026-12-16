"""An archived answer must replay along with the opening if its draw was temporarily unavailable."""
from contextlib import closing
import sqlite3
from unittest.mock import patch

from incident_audits_dialogue import Dialogue, OpeningKind, f, report, block


class TestReturningAnswer(Dialogue):
    def replay(self, permanent=False):
        self.pins[f.AUDITOR] = path = self.folder / "pair.sqlite"
        self.b = self.peer(f.AUDITOR)
        ticket = report(2, chain=self.genesis)
        self.core.include(ticket, 2)
        self.start([ticket], 5)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 1)
        self.respond(self.b, f.AUDITOR, {ticket.request})
        service = self.b.open_audits
        exact = service.answers[ticket.request][f.AUDITOR][1]
        self.a.open_audits.stop()
        self.core.chain.update({h: block(h, "B") for h in range(3, 7)})
        self.core.move(6)
        service.step()
        self.assertFalse(service.openings)
        with closing(sqlite3.connect(path)) as db:
            self.assertEqual(db.execute("SELECT subject FROM open_audit_branches").fetchall(),
                             [(ticket.request,)])
            self.assertEqual(db.execute("SELECT answer FROM open_audit_outbox").fetchall(), [(exact,)])
        service.stop()
        self.core.chain.clear()
        head = self.core.move(7)
        self.b = self.peer(f.AUDITOR)
        service = self.b.open_audits
        calls = []
        rpc = self.core.call

        def stall(method, args):
            if method == "getpgngoldauditdraw" and len(args) == 3 and args[2] == f.AUDITOR:
                calls.append(args[1])
                if args[1] == head and (permanent or len(calls) == 1):
                    raise OSError("Temporary unavailability during validation of the saved answer")
            return rpc(method, args)

        with patch.object(self.core, "call", side_effect=stall):
            service.step()
            self.assertIn(ticket.request, service.openings)
            self.assertFalse(service.answers)
            self.assertEqual(calls, [head])
            for _ in range(7):
                service.step()
            self.assertEqual(calls, [head, head])
            if permanent:
                self.assertFalse(service.answers)
                self.core.move(8)
                service.step()
            self.assertEqual(service.answers[ticket.request][f.AUDITOR][1], exact)
            self.assertFalse(service.receipt_pieces)
            self.respond(self.b, f.OTHER, {ticket.request})
            self.assertIsNotNone(self.qualify(self.b, {ticket.request}))

    def test_returning_answer_gets_one_same_head_retry(self):
        self.replay()

    def test_persistent_draw_waits_for_another_head(self):
        self.replay(permanent=True)
