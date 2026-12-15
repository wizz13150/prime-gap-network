from incident_ranges import Memory, exp


class Expired(Memory):
    def test_h21_four_holes_and_restart_exactly_at_e(self):
        owner = self.stage(exp.reservation(59))
        root = self.batch(owner)
        for n in (26, 70, 91):
            self.stage(exp.reservation(n))
        self.now = owner.deadline-1
        self.assertEqual(self.candidates(), [])
        self.now += 1
        self.restart()
        self.g.roots[exp.BLOCK] = root
        self.g.tip = exp.BLOCK
        for lag in (0, 1, 3*86400):
            self.now = owner.deadline+lag
            self.assertEqual(self.candidates(), [26, 70, 91])
            self.assertEqual(len(self.archive()), 3)
            self.assertTrue(all(deadline == owner.deadline for _, deadline, _ in self.archive()))
        self.assertEqual(self.settlement.batches.report_place(owner.request, owner.owner, 22)['block'], exp.BLOCK)
