"""The previous common relay is unavailable. Three direct peers suffice."""
from incident_audits_grants import Grants, OpeningKind, f, subject
from incident_audits_dialogue import AnswerKind


class DirectWork(Grants):
    def test_ticket_and_two_remote_auditors_without_the_old_relay(self):
        c = self.peer(f.OTHER)
        g = self.gateway(f.OWNER)
        self.core.chain[88] = g.tip
        self.core.move(88)
        r = self.assigned(g, 88)
        self.core.move(89)
        piece = self.batch(self.b, [r], 89)
        self.send_batch(piece, self.a)
        self.send_batch(piece, c)
        self.start([r], 90)
        key = subject(r, False)
        for peer, actor in ((self.b, f.AUDITOR), (c, f.OTHER)):
            self.assertEqual(self.transfer(OpeningKind, self.a, peer), 1)
            self.respond(peer, actor, {key})
            self.assertEqual(self.transfer(AnswerKind, peer, self.a), 1)
        self.assertIsNotNone(self.qualify(self.a, {key}))
        self.core.settled.add(key)
        self.core.move(91)
        self.assertIsNone(self.a.open_audits.collect())
