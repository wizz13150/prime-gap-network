"""Une coupure au même sommet ne doit pas figer le reçu du bloc abandonné."""
from incident_gold_reorg import ClaimsView, claims


class D09(ClaimsView):
    def test_receipt_only_reorg_with_transient_draw(self):
        self.above(76)
        self.core.add(250)
        request = self.core.blocks[-1][3]
        self.core.audited.add(request)
        self.core.add(366)
        self.assertEqual(self.pending({251, 367}), [367])
        self.core.blocks[-1] = ("ce" * 32, claims.claim_block(288, "ef" * 32), 288, "ef" * 32)
        self.core.audited.clear()
        tries = []
        def read(method, args):
            if method == 'getpgngoldauditdraw' and args[0] == 250:
                tries.append(args[1])
                if len(tries) == 1:
                    raise claims.CoreRpcError(-25, "try later")
            return self.core.call(method, args)
        self.view.call = read
        self.assertEqual(self.pending({251, 367, 289}), [289])
        self.assertEqual(self.pending({251, 367, 289}), [289, 251])
        self.assertEqual(tries, ['ce' * 32] * 2)
