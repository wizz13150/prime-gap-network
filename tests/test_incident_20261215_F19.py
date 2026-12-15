from incident_ranges import Memory, MODES, exp


class Neighbour(Memory):
    def test_hints_survive_restart_as_data_but_never_override_qualified_history(self):
        self.hints(exp.HOLES)
        for mode in MODES:
            self.new(mode, 26, [60])
            relay = exp.SearchedKind(self.service)
            relay.deliver(relay.encode(exp.HOLES))
            self.assertFalse(self.store.hinted())
            self.assertEqual(self.service.reserve().range, 26)
            self.assertNotIn(59, self.service.window()[2])
