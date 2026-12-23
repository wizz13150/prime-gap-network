"""An audit taken before its report's block is judged in time, no longer in blocks (Alex, 23 Dec 2026: "On va parler
en temps, on ne parle plus en bloc. Parce que les blocs peuvent arriver beaucoup plus vite ou beaucoup plus lentement").

From its height on, Core PriorAnchorAllowed reads the median times past of the two blocks: at most two hours between
them, however many blocks. Before the height, six blocks as before, bit for bit."""
from dataclasses import replace
from pathlib import Path
from threading import RLock
from types import SimpleNamespace
from unittest.mock import patch
import ast
import random
import re
import sys
import unittest

sys.dont_write_bytecode = True
import autonomous_rounds as ar  # noqa: E402
import relay_open_audits as relay  # noqa: E402
from gold_chain_rules import COLOUR_RULES, PRIOR_ANCHOR_REACH, PRIOR_ANCHOR_SECONDS, TWO_HOURS, latest_next_median_time  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
CORE = ROOT / "wallet" / "riecoin-core-upstream-v2606" / "src" / "pgn" / "gold_chain_rules.h"
FROM = 1000
TIMED = replace(COLOUR_RULES, timed_prior_anchor_from=FROM)
T0 = 1_800_000_000


def median_time_past(times, height):
    """Core CBlockIndex::GetMedianTimePast."""
    last = sorted(times[max(height - 10, 0):height + 1])
    return last[len(last) // 2]


def chain(spacing, blocks=1100):
    """(header times, median times past) of a branch whose blocks are `spacing` seconds apart."""
    times = [T0 + spacing * height for height in range(blocks)]
    return times, [median_time_past(times, height) for height in range(blocks)]


def rounds_on(times, tip):
    """An AutonomousRounds that has read the branch up to tip."""
    rounds = ar.AutonomousRounds.__new__(ar.AutonomousRounds)
    rounds.lock, rounds.head, rounds.height, rounds._heights = RLock(), f"{tip:064x}", tip, {}
    rounds.service = SimpleNamespace(genesis="00" * 32)
    rounds._views = {rounds.head: ar._ChainView(
        rounds.head, tip, {h: f"{h:064x}" for h in range(tip + 1)},
        {h: (times[h], median_time_past(times, h)) for h in range(tip + 1)})}
    return rounds


class Core:
    """getblockheader of a branch, by block hash."""
    def __init__(self, times, silent=False):
        self.times, self.silent, self.asked = times, silent, []

    def call(self, method, params):
        self.asked.append(method)
        if self.silent:
            raise OSError("Core does not answer")
        height = int(params[0], 16)
        return {"height": height, "time": self.times[height], "mediantime": median_time_past(self.times, height)}


class AnchorInTime(unittest.TestCase):
    def test_fast_blocks_no_longer_refuse_an_audit_two_hours_old(self):
        _, median = chain(60)  # a block a minute: twelve blocks are twelve minutes
        claim = FROM + 50
        for below in (1, 6, 7, 12, 13, 60, 120):
            self.assertIs(TIMED.prior_anchor_allowed(claim, claim - below, median[claim], median[claim - below]), True)
        self.assertIs(TIMED.prior_anchor_allowed(claim, claim - 121, median[claim], median[claim - 121]), False)

    def test_slow_blocks_no_longer_keep_an_audit_older_than_two_hours(self):
        _, median = chain(3000)  # a block every fifty minutes: six blocks are five hours
        claim = FROM + 50
        self.assertEqual([TIMED.prior_anchor_allowed(claim, claim - below, median[claim], median[claim - below])
                          for below in (1, 2, 3, 6)], [True, True, False, False])

    def test_two_hours_to_the_second(self):
        for apart, allowed in ((0, True), (TWO_HOURS - 1, True), (TWO_HOURS, True), (TWO_HOURS + 1, False)):
            self.assertIs(TIMED.prior_anchor_allowed(FROM, FROM - 1, T0 + apart, T0), allowed)
        self.assertEqual(PRIOR_ANCHOR_SECONDS, TWO_HOURS)

    def test_the_report_block_itself_and_blocks_above_it_are_never_an_earlier_anchor(self):
        for anchor in (0, FROM, FROM + 1):
            self.assertIs(TIMED.prior_anchor_allowed(FROM, anchor, T0, T0), False)

    def test_before_the_height_old_and_new_programs_judge_alike(self):
        """The lot before this one (b96a8b7f with its switch off) counted six blocks: below the height the answer is
        the same whatever the times, so both programs accept the same blocks until every node has updated."""
        def before(claim, anchor):
            return (0 < COLOUR_RULES.prior_anchor_from <= claim and 1 <= anchor < claim
                    and claim - anchor <= PRIOR_ANCHOR_REACH)
        for spacing in (60, 3000):
            _, median = chain(spacing)
            for claim in (2, 7, 500, FROM - 1):
                for anchor in range(max(claim - 20, 0), claim + 2):
                    self.assertIs(TIMED.prior_anchor_allowed(claim, anchor, median[claim], median[anchor]),
                                  before(claim, anchor))
                    self.assertIs(TIMED.prior_anchor_allowed(claim, anchor), before(claim, anchor))
        _, median = chain(60)
        self.assertTrue(TIMED.prior_anchor_allowed(FROM, FROM - 7, median[FROM], median[FROM - 7])
                        and not before(FROM, FROM - 7), "from the height on an older program refuses the block")
        self.assertFalse(COLOUR_RULES.timed_prior_anchor_from or COLOUR_RULES.prior_anchor_timed(1 << 30))

    def test_an_unknown_time_is_not_an_answer(self):
        self.assertIsNone(TIMED.prior_anchor_allowed(FROM, FROM - 1, None, T0))
        self.assertIsNone(TIMED.prior_anchor_allowed(FROM, FROM - 1, T0, None))
        self.assertIsNone(TIMED.prior_anchor_allowed(FROM, FROM - 1))

    def test_the_next_block_cannot_have_a_later_median_time(self):
        chance = random.Random(23)
        for _ in range(2000):
            times = [T0 + chance.randrange(100_000) for _ in range(chance.randrange(2, 30))]
            bound = latest_next_median_time(times)
            for own in (min(times) - 1, T0 + chance.randrange(100_000), max(times) + 1, max(times) + 10 ** 6):
                self.assertLessEqual(median_time_past(times + [own], len(times)), bound)
            self.assertEqual(median_time_past(times + [max(times) + 1], len(times)), bound)
        self.assertIsNone(latest_next_median_time([T0]))


class EngineReadsTheBranch(unittest.TestCase):
    def test_a_node_judges_as_core_on_the_blocks_it_has_read(self):
        for spacing, kept in ((60, 120), (3000, 2)):
            times, median = chain(spacing)
            rounds, claim = rounds_on(times, FROM + 60), FROM + 40
            self.assertEqual([rounds._in_reach(TIMED, claim, claim - below) for below in (1, kept, kept + 1)],
                             [True, True, False])
            self.assertEqual(rounds._median_time(claim), median[claim])

    def test_a_report_placed_in_the_next_block_is_judged_on_the_latest_time_that_block_can_have(self):
        times, _ = chain(600)
        rounds, tip = rounds_on(times, FROM + 60), FROM + 60
        late = median_time_past(times + [times[tip] + 10 ** 6], tip + 1)
        self.assertEqual(rounds._median_time(tip + 1), late)
        allowed = [below for below in range(1, 30) if rounds._in_reach(TIMED, tip + 1, tip + 1 - below)]
        self.assertEqual(allowed, list(range(1, 13)))  # twelve blocks of 600 s are two hours
        self.assertIsNone(rounds._median_time(tip + 2))

    def test_what_a_node_cannot_read_yet_stays_held(self):
        times, _ = chain(60)
        rounds = rounds_on(times, FROM + 60)
        rounds._views = {}
        self.assertIs(rounds._in_reach(TIMED, FROM + 40, FROM + 39), True)
        self.assertIsNone(rounds._in_reach(TIMED, FROM + 40, FROM + 39, None))
        self.assertIs(rounds._in_reach(TIMED, FROM - 1, FROM - 8), False)  # six blocks: no time is read

    def test_a_take_on_a_block_out_of_the_two_hours_is_stale(self):
        times, _ = chain(600)
        rounds, tip = rounds_on(times, FROM + 60), FROM + 60
        job = SimpleNamespace(draw=SimpleNamespace(beacon=f"{tip:064x}"), prior=False,
                              placed=SimpleNamespace(block=None, height=None))
        rounds._heights = {f"{h:064x}": h for h in range(tip + 1)}
        with patch.object(ar, "rules_for", lambda genesis: TIMED):
            self.assertEqual(rounds._anchor_verdict(job, f"{tip - 11:064x}"), tip - 11)  # twelve blocks below the next
            self.assertEqual(rounds._anchor_verdict(job, f"{tip - 12:064x}"), ar.STALE)
            rounds._views[rounds.head].times.pop(tip - 11)
            self.assertIsNone(rounds._anchor_verdict(job, f"{tip - 11:064x}"))

    def test_the_relay_judges_as_core_and_holds_nothing_when_core_is_silent(self):
        times, _ = chain(600)
        node = relay.OpenAuditService.__new__(relay.OpenAuditService)
        node.gateway, node.rpc = SimpleNamespace(genesis="00" * 32), Core(times)
        claim = FROM + 40
        with patch.object(relay, "rules_for", lambda genesis: TIMED):
            self.assertIs(node._prior_anchor_allowed(f"{claim:064x}", claim, f"{claim - 12:064x}"), True)
            self.assertIs(node._prior_anchor_allowed(f"{claim:064x}", claim, f"{claim - 13:064x}"), False)
            self.assertFalse(node._prior_anchor_allowed(f"{claim:064x}", claim - 1, f"{claim - 3:064x}"))
            node.rpc = Core(times, silent=True)
            self.assertFalse(node._prior_anchor_allowed(f"{claim:064x}", claim, f"{claim - 1:064x}"))
            node.rpc = Core(times)
            self.assertIs(node._prior_anchor_allowed(f"{FROM - 1:064x}", FROM - 1, f"{FROM - 7:064x}"), True)
            self.assertIs(node._prior_anchor_allowed(f"{FROM - 1:064x}", FROM - 1, f"{FROM - 8:064x}"), False)
            self.assertEqual(node.rpc.asked, ["getblockheader"] * 2)  # below the height: the anchor's height only


class DeliveredTogether(unittest.TestCase):
    def test_the_engine_and_core_carry_the_same_rule(self):
        engine = (ROOT / "src/engine/gold/gold_chain_rules.py").read_text("utf-8")
        values = {node.targets[0].id: ast.literal_eval(node.value) for node in ast.parse(engine).body
                  if isinstance(node, ast.Assign) and getattr(node.targets[0], "id", "") in (
                      "TIMED_PRIOR_ANCHOR_FROM_551F12D3", "PRIOR_ANCHOR_SECONDS", "PRIOR_ANCHOR_REACH")}
        core = CORE.read_text("utf-8")
        read = lambda name: int(re.search(name + r"\{(\d+)\}", core)[1])  # noqa: E731
        self.assertEqual(values, {"TIMED_PRIOR_ANCHOR_FROM_551F12D3": read("TimedPriorAnchorFrom551f12d3"),
                                  "PRIOR_ANCHOR_SECONDS": read("PriorAnchorSeconds"),
                                  "PRIOR_ANCHOR_REACH": read("PriorAnchorReach")})
        self.assertNotIn("LongPriorAnchor", core)
        self.assertNotIn("LONG_PRIOR_ANCHOR", engine)


if __name__ == "__main__":
    unittest.main()
