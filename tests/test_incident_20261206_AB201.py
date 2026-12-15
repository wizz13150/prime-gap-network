"""AB201 — old H78 answers 503; preserve its route before trying the other issuer."""
from incident_gold_routes import ForkRoute


class AB201(ForkRoute):
    def test_ticket_339_after_recovery(self):
        snapshot = self.retain(201)
        self.reopen()
        quote = self.check_recovery(201, snapshot)
        self.assertEqual(int(quote["range"]) + 1, 339)
        self.reopen()
        self.assertEqual(self.resume(201)[1], quote)
        self.client._gateways = (self.client._gateways[1],)
        self.assertNotEqual(self.resume(202)[1]["issued_round"], quote["issued_round"])
