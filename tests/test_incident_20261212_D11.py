"""Un changement de tête pendant la vérification d'ascendance ne vaut pas purge."""
from incident_gold_reorg import AuditFork, data, relay, patch


class D11(AuditFork):
    def test_unavailable_then_moving_ancestor_keeps_receipt(self):
        self.mine_until(77)
        self.receipt.deliver(self.relay_receipt)
        self.core.mine(audited=7)
        self.service.step()
        self.mine_until(78 + relay.SETTLE_DEPTH)
        call = self.core.call
        observed = []
        def rpc(method, args):
            if method == "getblockhash":
                observed.append(args[0])
                if len(observed) == 1:
                    raise TimeoutError("ancestor not known")
                result = call(method, args)
                self.change_tip("fc" * 32)
                self.core.branch[78] = "bd" * 32
                self.core.audited.clear()
                return result
            return call(method, args)
        with patch.object(self.core, "call", rpc):
            for _ in range(2):
                self.service.step()
                self.assertIn(data.REQUEST, self.service.receipt_pieces)
        self.assertEqual(observed[:2], [78, 78])
        self.assertEqual(self.service.collect(), "ab" * 200)
