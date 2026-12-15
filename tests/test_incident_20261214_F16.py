from incident_ranges import Memory, exp


class Included(Memory):
    def test_inclusion_at_e_and_reorg_only_release_on_other_branch(self):
        original = self.stage(exp.reservation(59))
        self.g.roots[exp.BLOCK] = self.batch(original)
        self.now = original.deadline
        self.g.tip = exp.BLOCK
        for delta in (0, 1, 3600):
            self.now = original.deadline + delta
            self.assertNotIn(59, self.candidates())
            self.assertFalse(self.archive())
            self.assertEqual(self.settlement.batches.report_place(original.request, exp.ALICE, 22)['block'], exp.BLOCK)
        self.g.tip = exp.FORK
        self.assertIn(59, self.candidates())
        self.assertEqual(len(self.archive()), 1)
        self.assertEqual(self.archive()[0][:2], (original.lease_wire(), original.deadline))
