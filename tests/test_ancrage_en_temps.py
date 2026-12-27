"""An audit taken before its report's block is judged in time, no longer in blocks (Alex, 23 Dec 2026: "On va parler
en temps, on ne parle plus en bloc. Parce que les blocs peuvent arriver beaucoup plus vite ou beaucoup plus lentement").

From its height on, Core PriorAnchorAllowed reads two header times: that of the block before the report's and that of
the anchor, at most two hours apart, however many blocks. The block before, not the report's own: its time is known
before the block comes, and a slow block never ages the audits taken on the tip before it. The header time, not the
median time past, which is five blocks late. Before the height, six blocks as before, bit for bit."""
from dataclasses import replace
from pathlib import Path
from threading import RLock
from types import SimpleNamespace
from unittest.mock import patch
import ast
import re
import sys
import unittest

sys.dont_write_bytecode = True
import autonomous_rounds as ar  # noqa: E402
import relay_open_audits as relay  # noqa: E402
import gold_chain_rules as rules  # noqa: E402
from gold_chain_rules import COLOUR_RULES, PRIOR_ANCHOR_REACH, PRIOR_ANCHOR_SECONDS, TWO_HOURS  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
CORE = ROOT / "wallet" / "riecoin-core-upstream-v2606" / "src" / "pgn" / "gold_chain_rules.h"
FROM = 1000
TIMED = replace(COLOUR_RULES, timed_prior_anchor_from=FROM)
T0 = 1_800_000_000


DRIFT = 15  # Core ContextualCheckBlockHeader: a header at most 15 s after the clock, at most 15 s before its parent's


def chain(spacing, blocks=1100):
    """The header times of a branch whose blocks are `spacing` seconds apart."""
    return [T0 + spacing * height for height in range(blocks)]


def rounds_on(times, tip):
    """An AutonomousRounds that has read the branch up to tip."""
    rounds = ar.AutonomousRounds.__new__(ar.AutonomousRounds)
    rounds.lock, rounds.head, rounds.height, rounds._heights = RLock(), f"{tip:064x}", tip, {}
    rounds.service = SimpleNamespace(genesis="00" * 32)
    rounds._views = {rounds.head: ar._ChainView(
        rounds.head, tip, {h: f"{h:064x}" for h in range(tip + 1)},
        dict(enumerate(times[:tip + 1])))}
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
        return {"height": height, "time": self.times[height], "mediantime": self.times[max(height - 5, 0)],
                "previousblockhash": f"{height - 1:064x}"}


def allowed(rules, times, claim, anchor):
    """As Core judges a report placed at claim and audited on anchor."""
    return rules.prior_anchor_allowed(claim, anchor, times[claim - 1], times[anchor])


class AnchorInTime(unittest.TestCase):
    def test_fast_blocks_no_longer_refuse_an_audit_two_hours_old(self):
        times = chain(60)  # a block a minute: twelve blocks are twelve minutes
        claim = FROM + 50
        for below in (1, 6, 7, 12, 13, 60, 121):
            self.assertIs(allowed(TIMED, times, claim, claim - below), True)
        self.assertIs(allowed(TIMED, times, claim, claim - 122), False)

    def test_slow_blocks_no_longer_keep_an_audit_older_than_two_hours(self):
        times = chain(3000)  # a block every fifty minutes: six blocks are five hours
        claim = FROM + 50
        self.assertEqual([allowed(TIMED, times, claim, claim - below) for below in (1, 2, 3, 4, 6)],
                         [True, True, True, False, False])

    def test_a_slow_block_never_ages_the_audits_taken_on_the_tip_before_it(self):
        """Blocks ten minutes apart, then one that takes 5 h 30 (the longest six blocks of 551f12d3 took as long).
        The audits taken while it was awaited are judged on the tip they were taken on: none is done again."""
        times = [T0 + 600 * height for height in range(FROM + 40)]
        slow = len(times)
        times += [times[-1] + 19800 + 600 * later for later in range(30)]
        self.assertEqual([below for below in range(1, 30) if allowed(TIMED, times, slow, slow - below)],
                         list(range(1, 14)))  # the tip and the two hours before it, as for any block
        self.assertIs(allowed(TIMED, times, slow, slow - 1), True)
        # Measured from the report's own block the slow block would have left it the tip alone or nothing at all.
        for later in range(1, 30):  # and no block after it is left without an anchor: its parent, always
            self.assertIs(allowed(TIMED, times, slow + later, slow + later - 1), True)

    def test_an_anchor_dated_after_the_parent_is_allowed(self):
        """Header times are not in order: a block may be dated up to 15 s before its parent. The audit taken on that
        parent is then "younger" than the block before the report: allowed, as any audit of less than two hours."""
        times = chain(600)
        claim = FROM + 50
        times[claim - 1] = times[claim - 2] - DRIFT  # the block before the report is dated before its own parent
        self.assertLess(times[claim - 1], times[claim - 2])
        self.assertIs(allowed(TIMED, times, claim, claim - 2), True)
        self.assertEqual([below for below in range(1, 30) if allowed(TIMED, times, claim, claim - below)],
                         list(range(1, 15)))  # one block more than usual, never a hole among them

    def test_a_header_dated_as_late_as_core_allows_moves_the_two_hours_by_fifteen_seconds(self):
        """The most a miner can do with the time of its block: 15 s after the clock. As the block before the report it
        ages every audit by 15 s; as the anchor it makes its own audits 15 s younger. Never a block of reach."""
        times, claim = chain(600), FROM + 50
        honest = [below for below in range(1, 30) if allowed(TIMED, times, claim, claim - below)]
        times[claim - 1] += DRIFT
        self.assertEqual([below for below in range(1, 30) if allowed(TIMED, times, claim, claim - below)], honest[:-1])
        times[claim - 1] -= DRIFT
        times[claim - 14] += DRIFT  # the first block out of the two hours, dated late: still out by 585 s
        self.assertEqual([below for below in range(1, 30) if allowed(TIMED, times, claim, claim - below)], honest)
        self.assertIs(TIMED.prior_anchor_allowed(claim, claim - 14, T0 + TWO_HOURS + DRIFT, T0 + DRIFT), True)

    def test_two_hours_to_the_second(self):
        for apart, verdict in ((0, True), (TWO_HOURS - 1, True), (TWO_HOURS, True), (TWO_HOURS + 1, False)):
            self.assertIs(TIMED.prior_anchor_allowed(FROM, FROM - 2, T0 + apart, T0), verdict)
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
            times = chain(spacing)
            for claim in (2, 7, 500, FROM - 1):
                for anchor in range(max(claim - 20, 0), claim + 2):
                    self.assertIs(allowed(TIMED, times, claim, anchor), before(claim, anchor))
                    self.assertIs(TIMED.prior_anchor_allowed(claim, anchor), before(claim, anchor))
        times = chain(60)
        self.assertTrue(allowed(TIMED, times, FROM, FROM - 7) and not before(FROM, FROM - 7),
                        "from the height on an older program refuses the block")
        self.assertFalse(replace(COLOUR_RULES, timed_prior_anchor_from=0).prior_anchor_timed(1 << 30))
        # Beta 144 turns it on for the running network, at the height where the search moves.
        self.assertEqual(COLOUR_RULES.timed_prior_anchor_from, rules.TICKET_CLOSED_FROM_551F12D3)

    def test_an_unknown_time_is_not_an_answer(self):
        self.assertIsNone(TIMED.prior_anchor_allowed(FROM, FROM - 1, None, T0))
        self.assertIsNone(TIMED.prior_anchor_allowed(FROM, FROM - 1, T0, None))
        self.assertIsNone(TIMED.prior_anchor_allowed(FROM, FROM - 1))


class EngineReadsTheBranch(unittest.TestCase):
    def test_a_node_judges_as_core_on_the_blocks_it_has_read(self):
        for spacing, kept in ((60, 121), (3000, 3)):
            times = chain(spacing)
            rounds, claim = rounds_on(times, FROM + 60), FROM + 40
            self.assertEqual([rounds._in_reach(TIMED, claim, claim - below) for below in (1, kept, kept + 1)],
                             [True, True, False])
            for below in range(1, 140):
                self.assertIs(rounds._in_reach(TIMED, claim, claim - below), allowed(TIMED, times, claim, claim - below))

    def test_a_report_not_yet_in_a_block_is_judged_on_the_tip_as_core_will(self):
        times = chain(600)
        rounds, tip = rounds_on(times, FROM + 60), FROM + 60
        allowed_now = [below for below in range(1, 30) if rounds._in_reach(TIMED, tip + 1, tip + 1 - below)]
        self.assertEqual(allowed_now, list(range(1, 14)))  # the tip, and the twelve blocks of its two hours
        times.append(times[-1] + 19800)  # whenever the next block comes, Core says the same
        self.assertEqual([below for below in range(1, 30) if allowed(TIMED, times, tip + 1, tip + 1 - below)], allowed_now)
        self.assertIsNone(rounds._in_reach(TIMED, tip + 2, tip, None))  # two blocks ahead: nobody knows

    def test_what_a_node_cannot_read_yet_stays_held(self):
        times = chain(60)
        rounds = rounds_on(times, FROM + 60)
        rounds._views = {}
        self.assertIs(rounds._in_reach(TIMED, FROM + 40, FROM + 39), True)
        self.assertIsNone(rounds._in_reach(TIMED, FROM + 40, FROM + 39, None))
        self.assertIs(rounds._in_reach(TIMED, FROM - 1, FROM - 8), False)  # six blocks: no time is read

    def test_a_take_on_a_block_out_of_the_two_hours_is_stale(self):
        times = chain(600)
        rounds, tip = rounds_on(times, FROM + 60), FROM + 60
        job = SimpleNamespace(draw=SimpleNamespace(beacon=f"{tip:064x}"), prior=False,
                              placed=SimpleNamespace(block=None, height=None))
        rounds._heights = {f"{h:064x}": h for h in range(tip + 1)}
        with patch.object(ar, "rules_for", lambda genesis: TIMED):
            self.assertEqual(rounds._anchor_verdict(job, f"{tip - 12:064x}"), tip - 12)  # two hours before the tip
            self.assertEqual(rounds._anchor_verdict(job, f"{tip - 13:064x}"), ar.STALE)
            rounds._views[rounds.head].times.pop(tip - 12)
            self.assertIsNone(rounds._anchor_verdict(job, f"{tip - 12:064x}"))

    def test_the_relay_judges_as_core_and_holds_nothing_when_core_is_silent(self):
        times = chain(600)
        node = relay.OpenAuditService.__new__(relay.OpenAuditService)
        node.gateway, node.rpc, node._headers = SimpleNamespace(genesis="00" * 32), Core(times), {}
        claim = FROM + 40
        with patch.object(relay, "rules_for", lambda genesis: TIMED):
            self.assertIs(node._prior_anchor_allowed(f"{claim:064x}", claim, f"{claim - 13:064x}"), True)
            self.assertIs(node._prior_anchor_allowed(f"{claim:064x}", claim, f"{claim - 14:064x}"), False)
            self.assertFalse(node._prior_anchor_allowed(f"{claim:064x}", claim - 1, f"{claim - 3:064x}"))
            self.assertEqual(node.rpc.asked, ["getblockheader"] * 5)  # the claim, its parent, three anchors: once each
            node.rpc = Core(times, silent=True)
            self.assertFalse(node._prior_anchor_allowed(f"{claim:064x}", claim, f"{claim - 2:064x}"))
            self.assertIs(node._prior_anchor_allowed(f"{claim:064x}", claim, f"{claim - 13:064x}"), True)  # read before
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
