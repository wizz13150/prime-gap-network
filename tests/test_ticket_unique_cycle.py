"""The whole production cycle under the one-report rule: every existing case, then a ticket carried by a block,
never audited, mined again by another miner after its hour while the Golds keep becoming blocks."""
from dataclasses import replace
import unittest
from unittest.mock import patch

import test_expired_self_reports as exp
import test_gold_production_cycle as cycle
import compact_audit_worker as audit
import gold_chain_rules
from gold_chain_rules import RULE_TABLE, WEEKLY_AUDIT_RULES

LOST = 1466


class UniqueCycle(cycle.ProductionCycle):
    def setUp(self):
        rules = replace(WEEKLY_AUDIT_RULES, ticket_unique_from=1)
        table = tuple((g, rules if g == exp.CHAIN else r) for g, r in RULE_TABLE)
        self.enterContext(patch.object(gold_chain_rules, "RULE_TABLE", table))
        super().setUp()
        call = self.core.call

        def timed(method, args):  # a real header always has its time
            result = call(method, args)
            return dict(result, time=self.f.now) if method == "getblockheader" else result

        self.f.g._call = timed
        self.f.g.rpc = type("Rpc", (), dict(call=staticmethod(timed)))()

    def free(self, *window):
        self.f.g.window = list(window)
        self.f.service._window = (None, None, ())  # the fake chain changes its window without a new block
        return self.f.service._draw_window(self.f.service.window())

    def test_reissue_then_late_inclusion_rechecks_previous_generation_on_restart(self):
        # Its range holds a claimed Gold: Core itself closes it. Only today's local pin disappears here; the
        # archived generation must still open its audit.
        with patch.object(type(self.f.store), "spent", return_value={LOST}):
            super().test_reissue_then_late_inclusion_rechecks_previous_generation_on_restart()

    def test_lost_ticket_returns_at_its_hour_and_golds_still_become_blocks(self):
        f = self.f
        lost = f.stage(exp.reservation(LOST, issued=f.now))
        self.fixture.retain(lost, audit.compact_report_path(self.p.root, lost.request))
        first = self.produce(1478)  # its block carries the lost ticket's report
        place = self.fixture.batch.report_place(lost.request, lost.owner, self.core.height)
        self.assertEqual(place["height"], 441)
        f.now = lost.deadline - 1
        self.assertNotIn(LOST, self.free(1353, LOST))
        f.now += 1
        self.assertIn(LOST, self.free(1353, LOST))

        again = f.stage(exp.reservation(LOST, exp.BOB, f.now))
        self.assertEqual(again.request, lost.request)
        self.produce(1353)  # the next Gold is a block, and it carries the second report
        self.assertEqual(self.core.height, 442)
        batch = self.fixture.batch
        self.assertEqual(batch.report_place(again.request, exp.BOB, 442)["height"], 442)
        self.assertEqual(batch.report_place(lost.request, lost.owner, 442)["height"], 441)
        self.assertEqual(self.inclusion(lost.request)["owner"], exp.BOB)
        self.assertEqual(self.inclusion(first)["height"], 441)
        # The first miner's engine goes on: its old report neither stops its audits nor its queue.
        self.fixture.handoff.open_audit_round(f.g.tip)
        self.assertIn(first, self.service.openings, self.fixture.handoff.status.call_args_list)


del cycle.ProductionCycle  # run once, by its own file
if __name__ == "__main__":
    unittest.main()
