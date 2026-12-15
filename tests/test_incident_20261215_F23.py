from incident_ranges import Memory, MODES, exp


class Frontier(Memory):
    def test_m11_868_and_869_together_with_recovered_hole_and_canonical_60(self):
        for i, mode in enumerate(MODES):
            self.empty_node('mixed'+str(i))
            self.hints([8, 26, 49, 59, 867])
            self.new(mode, 867, [9, 50, 868])
            self.assertEqual(self.service.reserve().range+1, 869)
            self.empty_node('holes'+str(i))
            self.hints([8, 26, 49, 59, 867])
            self.new(mode, settled=[9, 50, 868])
            self.g.window = [8, 26, 49, 59, 70, 91, 867, 868]
            included = self.stage(exp.reservation(59, issued=self.now))
            self.g.roots[exp.BLOCK] = self.batch(included)
            self.now = included.deadline + 1
            self.g.tip = exp.BLOCK
            self.assertEqual(self.service.reserve().range, 26)
            self.assertFalse({8, 49, 59, 867} & set(self.draw.call_args.args[0]))
            self.assertFalse(self.archive())
