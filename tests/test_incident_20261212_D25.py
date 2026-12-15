"""La vue débranchée à H85 doit rejoindre les voisins sans conserver le paiement orphelin."""
from incident_gold_reorg import ClaimsView, claims


class D25(ClaimsView):
    def test_restart_at_h84_then_converge_without_duplicate_251_367(self):
        self.above(82)
        self.core.add(250)
        self.core.add(366)
        both = [r[3] for r in self.core.blocks[-2:]]
        self.core.add(77)
        old_h85 = self.core.blocks[-1][0]
        self.core.audited.update(both)
        self.assertEqual(self.pending({251, 367}), [])
        self.view = claims.ChainGoldClaims(self.core.call)  # restart at H84
        self.core.blocks.pop()
        self.core.audited.clear()
        self.assertEqual(self.pending({251, 367}), [367, 251])
        self.core.blocks.append(("ff" * 32, claims.claim_block(392, "dd" * 32), 392, "dd" * 32))
        self.assertNotEqual(self.core.blocks[-1][0], old_h85)
        self.core.audited.add(both[0])
        self.assertEqual(self.pending({251, 367}), [367])
        self.core.add(99)
        self.core.audited.add(both[1])
        self.assertFalse(self.pending({251, 367}))
        second = claims.ChainGoldClaims(self.core.call)
        tip = dict(head_hash=self.core.blocks[-1][0], head_height=86)
        self.assertEqual(second.pending(tip), self.view.pending(tip))
        self.assertEqual([self.view.gold_blocks()[i][0] for i in ("251", "367")], [83, 84])
