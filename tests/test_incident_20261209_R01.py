from incident_ranges import Memory, exp


class Collision(Memory):
    def test_range_38_rival_report_replaces_the_losing_reservation_before_expiry(self):
        for i, mode in enumerate((None, 'lowest_unsearched')):
            self.empty_node('rival'+str(i))
            self.new(mode, 38)
            own = self.service.reserve()
            self.assertEqual(own.range, 38)
            other = exp.reservation(38, exp.BOB, issued=own.issued)
            self.stage(other)
            for minutes in (1, 21, 40):
                self.now = own.issued + minutes*60
                next_piece = self.service.reserve()
                self.assertEqual(next_piece.range, 39)
                self.assertNotEqual(next_piece.request, own.request)
                self.assertEqual(next_piece.deadline, own.issued+60+exp.HOUR)
                self.assertNotIn(38, self.store.live(self.now))
                with self.assertRaises(exp.InvalidScope):
                    self.stage(own)
