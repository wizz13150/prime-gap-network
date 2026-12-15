"""Refus du premier puis changement de sommet pendant la collecte du second."""
from incident_gold_reorg import AuditFork, data, patch


class D38(AuditFork):
    def test_retry_first_and_discard_second_if_tip_changed(self):
        self.receipt.deliver(self.relay_receipt)
        self.receipt.deliver(self.receipt.encode(data.CHAIN, data.REQUEST2, 9, "cd" * 200))
        call = self.core.call
        def rpc(method, args):
            if method == "pgnpreviewearlyaudit":
                if args[-1] == "ab"*200:
                    raise TimeoutError("busy")
                result = call(method, args)
                self.core.mine(audited=9)
                return result
            return call(method, args)
        with patch.object(self.core, "call", rpc):
            self.assertIsNone(self.service.collect())
        self.assertEqual(self.service.collect(), "ab" * 200)
        self.core.mine(audited=7)
        self.assertIsNone(self.service.collect())
