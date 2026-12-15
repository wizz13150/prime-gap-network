"""AB — Core RPC presents two H78 forks then its selected H80 and H81 to the claim cache."""
from incident_gold_reorg import ClaimsView, claims


class AB(ClaimsView):
    def test_equal_height_then_convergence_and_next_block(self):
        self.above(77)
        sibling = claims.FakeCore()
        sibling.blocks[:] = self.core.blocks
        second = claims.ChainGoldClaims(sibling.call)
        sibling.blocks.append(("ff" * 32, claims.claim_block(255, "ee" * 32), 255, "ee" * 32))
        self.core.add(289)
        head = lambda core: dict(head_height=len(core.blocks), head_hash=core.blocks[-1][0])
        self.assertEqual(self.pending({256, 290}), [290])
        self.assertEqual(second.pending(head(sibling))[0]["range"], 255)
        self.assertNotEqual(head(self.core), head(sibling))
        self.core.add(300)
        self.core.add(338)
        sibling.blocks[:] = self.core.blocks
        for height in (80, 81):
            if height == 81:
                self.core.add(370)
                sibling.add(370)
            self.assertEqual(head(self.core), head(sibling))
            self.assertEqual(self.view.pending(head(self.core)), second.pending(head(sibling)))
            self.assertEqual(self.view.gold_blocks(), second.gold_blocks())
            self.assertNotIn("256", second.gold_blocks())
            self.assertEqual(second.gold_blocks()["290"][0], 78)
