"""AB202 — 202 to 204 all retain stale H78 work routes after an audit."""
from incident_gold_routes import ForkRoute


class AB202(ForkRoute):
    def test_reconcile_all_three_retained_routes(self):
        routes = {n: self.retain(n) for n in (202, 203, 204)}
        self.reopen()
        observed = [self.check_recovery(n, saved)["issued_round"] for n, saved in routes.items()]
        self.assertEqual(len(set(observed)), 3)
        self.assertEqual(len(self.pending), 3)
