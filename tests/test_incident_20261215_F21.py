from incident_ranges import Memory, MODES, TICKETS, exp, observed_pairs


class EmptyLedger(Memory):
    def test_h487_each_pair_across_pages_before_the_draw(self):
        pairs = observed_pairs()
        self.assertEqual(len({n for n, *_ in pairs}), 29)
        for mode in MODES:
            for n, _, _, left, right in pairs:
                with self.subTest(mode=mode, ticket=n):
                    self.empty_node(f'h487-{mode}-{n}')
                    self.new(mode)
                    # The target is the lowest choice. The only other range is free.
                    self.g.window = [n-1, 1500]
                    # The target pair straddles the boundary between the two 100-row pages.
                    rows = [(i, exp.BOB) for i in range(2000, 2099)]
                    rows.extend([(n-1, left), (n-1, right)])
                    rows.extend((m-1, owner) for m, _, _, x, y in pairs if m != n for owner in (x, y))
                    self.settled = [index for index, _ in rows]

                    def owners(view):
                        for offset, lease in enumerate(view['state']['leases'], view['offset']):
                            lease['miner_script'] = rows[offset][1]

                    self.mutate = owners
                    self.assertEqual(self.service.reserve().range, 1500)
                    if mode != 'lowest_unsearched':
                        self.assertEqual(self.pages, [0, 100])
                    self.assertTrue(self.draw.called)
                    for args in self.draw.call_args_list:
                        self.assertNotIn(n-1, args.args[0])

    def test_reinstalled_114_and_filtered_core_partial_hints_and_live_work(self):
        for i, mode in enumerate(MODES):
            for j, first in enumerate((8, 49, 867, 963, 1001, 1086)):
                for hinted in (True, False):
                    self.empty_node(f'empty{i}-{j}-{hinted}')
                    self.new(mode, first, TICKETS)
                    if hinted:
                        self.hints([8, 867])
                    # The 29 duplicated settlements may straddle a page boundary.
                    self.settled = list(range(2000, 2095)) + self.settled*2
                    if j % 2:
                        self.settled.reverse()
                    held = self.service.reserve()
                    self.assertFalse(set(self.draw.call_args.args[0]) & set(self.settled))
                    self.assertNotIn(held.range, self.settled)
                    self.g.tip = exp.BLOCK
                    self.g.window = list(range(1500, 1900))
                    self.assertEqual(self.service.reserve(), held)
                    self.settled.append(held.range)
                    self.g.tip = exp.FORK
                    self.assertNotEqual(self.service.reserve().range, held.range)
