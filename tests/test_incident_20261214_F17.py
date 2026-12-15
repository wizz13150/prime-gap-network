from incident_ranges import Memory, exp


class Reassignment(Memory):
    def test_38_reassignment_with_delayed_old_report_before_and_after_restart(self):
        for actor in (exp.ALICE, exp.BOB):
            self.empty_node('new-owner'+actor[-2:])
            old = self.stage(exp.reservation(38, issued=self.now))
            self.now = old.deadline
            self.service.window()
            replacement = exp.reservation(38, actor, self.now)
            self.assertEqual(old.request, replacement.request)
            self.assertNotEqual(old.generation, replacement.generation)
            for lag in (0, 1):
                self.now = old.deadline + lag
                self.restart()
                with self.assertRaises(exp.InvalidScope):
                    self.stage(old)
                self.stage(replacement)
                self.assertEqual(self.db.execute('SELECT proof FROM compact_gold_assignments').fetchall(),
                                 [(replacement.lease_wire(),)])
                self.assertEqual(len(self.archive()), 1)
