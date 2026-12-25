from incident_ranges import exp
from incident_reserve_fixture import DRAW_POOL, LEDGER_WIDTH, Reserve
from incident_reserve_window import CURRENT, LEGACY


class SettledPool(Reserve):
    def test_R03_settled_non_gold_does_not_consume_the_400_slots(self):
        # Ticket 62 closed by a Gold, ticket 27 unsearched, all other low reports settled.
        closed = {61}
        settled = set(range(400)) - closed - {26}
        expected = (26, *range(400, 799))
        ledger_expected = (26, *range(400, 400 + LEDGER_WIDTH - 1))
        for tip, source, ledger, mode in (
                (exp.PARENT, LEGACY, False, None),
                (exp.BLOCK, CURRENT, False, "frontier"),
                (exp.FORK, CURRENT, True, "lowest_unsearched")):
            with self.subTest(mode=mode):
                self.g.tip = tip
                self.pages.clear()
                raw = self.install(source, closed, settled, ledger=ledger, pending=(26,))
                self.assertEqual(self.g.mode, mode)
                if ledger:
                    self.assert_window(raw, ledger_expected)
                else:
                    self.assertEqual(set(raw) - settled, {26, 400})
                observed = self.service.window()
                self.assert_window(observed[2], ledger_expected if ledger else expected)
                self.assertEqual(self.pages, [] if ledger else [0, 100, 200, 300])
                # self_admitted alone would let 399 back in. Force the tip-specific settlement lookup.
                self.assertNotIn(399, self.service.open_ranges(observed, 399))
                self.assertEqual(self.pages, [0, 100, 200, 300])
        self.assertEqual(self.service.reserve().range, 26)
        self.assert_window(self.draw.call_args.args[0], ledger_expected[:DRAW_POOL])

        # Another tip settles 27. A page belonging to the former tip must not advance the cache.
        self.g.tip = "48" * 32
        self.install(LEGACY, closed, settled | {26})

        def stale_second_page(view):
            if view["offset"] == 100:
                view["state"]["bestblockhash"] = exp.FORK

        self.mutate = stale_second_page
        with self.assertRaises(exp.HeadChanged):
            self.service.reserve()
        self.mutate = lambda view: None
        self.pages.clear()
        self.assertEqual(self.service.reserve().range, 400)
        self.assertEqual(self.pages, [0, 100, 200, 300])
        self.assert_window(self.service.window()[2], range(400, 800))
