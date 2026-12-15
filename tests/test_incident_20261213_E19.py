"""H150/H157. Regression guard on the installed engine, not a verdict on b119."""
from incident_audits_dialogue import Dialogue, OpeningKind, report


class LocalWinner(Dialogue):
    def test_two_wins_across_seven_heads_on_the_owners_gateway(self):
        for h in (150, 157):
            # Ticket IDs not captured. Keep winner role and observed block heights.
            winner = report(1000+h)
            self.core.move(h)
            self.batch(self.a, [report(2000+h)], h, winner=winner)
            self.start([winner], h)
            self.assertNotIn(winner.request, self.a.open_audits.openings)
            self.core.move(h+1)
            self.owner.open_audit_round(self.core.head)
            self.assertGreaterEqual(self.transfer(OpeningKind, self.a, self.b), 1)
            self.finish({winner.request})
            self.a.open_audits.step()
            self.b.open_audits.step()
            self.assertIn(winner.request, self.core.settled)
