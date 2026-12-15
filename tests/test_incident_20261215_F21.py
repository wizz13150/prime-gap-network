from incident_ranges import Memory, MODES, TICKETS, exp


class EmptyLedger(Memory):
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
