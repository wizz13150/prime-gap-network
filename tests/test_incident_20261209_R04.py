from incident_ranges import exp
from incident_reserve_fixture import DRAW_POOL, LEDGER_WIDTH, Reserve
from incident_reserve_window import CURRENT, LEGACY


class LowestHoles(Reserve):
    def test_R04_high_gold_low_holes_and_canonical_member_after_expiry(self):
        # Synthetic reports reproduce the placement, not the original signatures or the H487 ledger.
        self.install(CURRENT, {0}, set())
        member = self.stage(exp.reservation(59))
        winner = self.stage(exp.reservation(61, exp.BOB))
        self.g.roots[exp.BLOCK] = self.batch(winner)
        for n in (26, 70, 91):
            self.stage(exp.reservation(n))
        self.g.tip = exp.BLOCK
        self.install(CURRENT, {0, 61}, set())
        self.now += exp.HOUR - 1
        self.assertEqual(self.candidates(), [])
        payload = self.payload(member)
        report = exp.GoldReport(exp.CHAIN, member.request, member.range, 0, member.owner,
                                payload["count_root"], payload["scientific_root"], member.lease_wire())
        place = self.settlement.batches.report_place(member.request, member.owner, 25, report, strict=True)
        self.assertIsNotNone(place)
        self.assertEqual((place["height"], place["position"], place["block"]), (25, 1, exp.BLOCK))

        # Top is physical index 730 (ticket 731). Four old holes, sparse activity higher up.
        self.now += 3 * 86400
        closed = {0, 61, 730}
        gaps = set(exp.HOLES) | set(range(182, 730, 13))
        settled = set(range(731)) - closed - gaps
        expected = tuple(sorted(gaps)) + tuple(range(731, 731 + LEDGER_WIDTH - len(gaps)))
        self.g.tip = "47" * 32
        raw = self.install(LEGACY, closed, settled)
        self.assertEqual(raw[0], 531)
        old = self.service.window()
        self.assertEqual(len(old[2]), 400)
        self.assertFalse(set(old[2]) & (settled | closed | set(exp.HOLES)))
        self.assertIn(26, self.service.open_ranges(old, 26))
        self.assertNotIn(25, self.service.open_ranges(old, 25))
        self.assertEqual(self.archive(), [])

        self.g.tip = exp.FORK
        raw = self.install(CURRENT, closed, settled, pending=exp.HOLES)
        self.assert_window(raw, expected)
        self.assert_window(self.service.window()[2], expected)
        self.assertEqual(self.candidates(), [26, 70, 91])
        self.assertEqual(len(self.archive()), 3)
        pool = tuple(n for n in expected if n != 59)[:DRAW_POOL]
        # Either of the two random choices can put an old hole ahead of a newer range.
        self.draw.side_effect = (pool[-1], 70, 91, pool[-1])
        self.assertEqual([self.store.draw(expected), self.store.draw(expected)], [70, 91])
        self.draw.side_effect = min
        self.draw.reset_mock()
        self.assertEqual(self.service.reserve().range, 26)
        self.assertEqual(self.draw.call_count, 2)
        for call in self.draw.call_args_list:
            self.assert_window(call.args[0], pool)
        retained = self.settlement.batches.report_place(member.request, member.owner, 487, report, strict=True)
        self.assertEqual(retained, place)
