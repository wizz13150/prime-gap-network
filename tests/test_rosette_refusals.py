"""A refusal by the node is final, not an outage: it must not hold the other rosettes back (LB, 16 Dec 2026).

The chain takes only the rosettes of a ticket whose Gold won a block, and judges them with the Gold target of the
block after that Gold. The miner offers the rosettes of every settled ticket, filtered with the ticket's own target.
Real miner step, real node queue. The chain's verdict and the transport are fixtures.
"""
import unittest

from incident_gold_reorg import data, worker
from incident_gold_rosettes import RosetteFlow, r
from light_gateway import InvalidScope
from test_rosette_restart import one_pass


class Refusals(RosetteFlow):
    def setUp(self):
        super().setUp()
        self.down = False
        self.archive = self.path.with_suffix(".json.settled")

    def stage(self, head, script):
        try:
            return super().stage(head, script)
        except InvalidScope:  # loopback_http answers 400, light_work_client raises this
            raise worker.WorkConnectionError("Work service returned HTTP 400").at(
                ("127.0.0.1", 1, ""), "/v1/rosette-claims", 400) from None

    def claims(self, *numbers):
        """Several rosettes of this one ticket, kept by the miner as it builds them."""
        made = []
        for number in numbers:
            claim = r.Claim(number, segment=number)
            # Real wire: segment, record, no sibling, then the two proof fields.
            claim.entry = bytes.fromhex(data.REQUEST)[::-1] + claim.entry[32:37] + bytes([0, 1, 0xaa, 1, number])
            claim.key, claim.request = r.claim_wire_key(claim.entry), data.REQUEST
            self.rpc.claims[claim.entry] = claim
            made.append(claim)
        self.prepared.write_bytes(r.script_of(*made).encode("ascii"))
        return made

    def won_a_block(self):
        state = worker.read_state(self.archive)
        self.archive.write_bytes(worker.canonical_bytes(
            dict(state, gold_membership_root="a1" * 32, rosette_root="a2" * 32)) + b"\n")

    def passes(self, count):
        miner = self.new_worker()
        for _ in range(count):
            one_pass(miner)
        return miner

    def test_a_ticket_without_a_gold_is_offered_once(self):
        # 16 Dec 2026, block 608: 133 tickets have their rosettes in the chain, each one won a block. The others,
        # two tickets out of three, were offered again and again before those of the next Gold.
        self.rpc.refused.add(self.claim.gap)
        miner = self.passes(10)
        self.assertEqual(self.sent, [self.raw])
        self.assertFalse(miner._rosettes_due)
        self.assertFalse(self.prepared.exists())
        self.assertTrue(self.archive.is_file(), "the settled report itself is never touched")

    def test_one_claim_outside_the_target_never_takes_the_others(self):
        # Blocks 522 and 523: target 27.5 for the tickets, 28 for the chain one block later. Nothing was carried.
        self.won_a_block()
        kept, below, also = self.claims(1, 2, 3)
        self.rpc.refused.add(below.gap)
        self.passes(3)
        self.assertEqual(self.block(), r.script_of(kept, also))
        self.assertFalse(self.prepared.exists())

    def test_a_gold_refused_whole_is_tried_a_bounded_number_of_times(self):
        self.won_a_block()
        for claim in self.claims(1, 2):
            self.rpc.refused.add(claim.gap)
        whole = self.prepared.read_text("ascii")
        miner = self.passes(worker.ROSETTE_ATTEMPTS + 4)
        self.assertEqual(self.sent.count(whole), worker.ROSETTE_ATTEMPTS)
        self.assertFalse(miner._rosettes_due)
        self.assertIsNone(self.block())

    def test_an_outage_between_two_halves_loses_nothing(self):
        self.won_a_block()
        kept, below, also = self.claims(1, 2, 3)
        self.rpc.refused.add(below.gap)
        before = self.prepared.read_bytes()
        answer = self.client.stage_rosette_claims

        def cut(head, script):
            if len(self.sent) == 2:
                raise worker.WorkServiceUnavailable("unreachable")
            return answer(head, script)

        self.client.stage_rosette_claims = cut
        one_pass(self.new_worker())
        self.assertEqual(self.prepared.read_bytes(), before)
        self.client.stage_rosette_claims = answer
        self.passes(1)
        self.assertEqual(self.block(), r.script_of(kept, also))

    def test_an_outage_is_still_not_an_attempt(self):
        self.down = True
        self.passes(worker.ROSETTE_ATTEMPTS + 2)
        self.down = False
        self.passes(1)
        self.assertEqual(self.block(), self.raw)


if __name__ == "__main__":
    unittest.main()
