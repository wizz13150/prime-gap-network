"""La branche gagnante doit pouvoir reprendre l'ouverture ET le reçu une fois."""
from incident_gold_reorg import AuditFork, data, relay


class D37(AuditFork):
    def test_reaccept_after_settlement_disappears_at_equal_height(self):
        self.mine_until(77)
        self.opening.deliver(self.data)
        self.receipt.deliver(self.relay_receipt)
        self.core.mine(audited=7)
        self.service.step()
        self.mine_until(78 + relay.SETTLE_DEPTH)
        self.service.step()
        self.assertIs(self.opening.verify(self.data), data.STALE)
        self.assertIs(self.receipt.verify(self.relay_receipt), data.STALE)
        self.core.audited.clear()
        self.core.branch[78] = "ba" * 32
        self.change_tip("cc" * 32)
        self.assertIs(self.opening.verify(self.data), True)
        self.opening.deliver(self.data)
        self.assertIs(self.receipt.verify(self.relay_receipt), True)
        self.receipt.deliver(self.relay_receipt)
        self.assertEqual(self.service.collect(), "ab" * 200)
        self.core.mine(audited=7)
        self.assertIsNone(self.service.collect())
