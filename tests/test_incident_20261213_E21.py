"""Rangement immédiat, offre différée, inscription unique après incident de passerelle."""
from incident_gold_rosettes import RosetteFlow


class E21(RosetteFlow):
    def test_idle_offer_retries_the_exact_proof_then_deduplicates(self):
        self.idle()
        self.assertEqual(self.sent, [self.raw])
        self.assertTrue(self.prepared.is_file())
        self.assertIsNone(self.block())
        self.down = False
        self.idle()
        self.idle()
        self.assertEqual(self.sent, [self.raw, self.raw])
        self.assertFalse(self.prepared.exists())
        self.queue.stage(dict(head_hash=self.core.head, claims=self.raw))
        self.assertEqual(self.block(), self.raw)
        self.rpc.confirmed.add(self.claim.gap)
        self.assertIsNone(self.block())
