from incident_ranges import Memory, MODES


class Reinstall(Memory):
    def test_empty_store_does_not_repeat_the_first_28_qualified_tickets(self):
        for i, mode in enumerate(MODES):
            self.empty_node('new'+str(i))
            self.new(mode, 2000, range(2001, 2029))
            self.assertFalse(self.store.hinted())
            self.assertFalse(self.store.spent(None))
            self.assertEqual(self.service.reserve().range, 2028)
            self.assertFalse(set(self.draw.call_args.args[0]) & set(range(2000, 2028)))
