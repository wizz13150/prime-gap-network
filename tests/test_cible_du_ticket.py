"""The Gold target of a ticket is the one of its start (Robert, 23 Dec 2026).

"Ce que le mineur voit dans sa range est ce qui lui est payé": for the Gold and for every colour of rosette. A gap is
a Gold at the target of its ticket or above, a rosette below it, never both and never neither, whatever the blocks ask
while the ticket runs. Core fixes that target when the report enters the chain (gold_ticket_target.h); a node gives its
miners the rows to seal with the same one (getpgnstate gold_ticket_targets, ticket_target here).
"""
import ast
from fractions import Fraction
from pathlib import Path
import re
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest import mock

from compact_gold_rosettes import CompactGoldRosettes
import gold_chain_rules
from gold_chain_rules import COLOUR_RULES, ONE_HOUR, ticket_target, ticket_target_rows
from incident_gold_refus import assignment, engine
import light_ticket_cycle
from light_ticket_cycle import LightTicketCycle
from light_work_client import LightWorkClient
import test_noeud_millisecondes as node

ROOT = Path(__file__).resolve().parents[1]
CORE = ROOT / "wallet/riecoin-core-upstream-v2606/src/pgn"
CHAIN = "ab" * 32
T = 1_800_000_000


def rows(*targets, spacing=600):
    """One block every ten minutes from T, each with the target its child had to meet (tenths of a merit)."""
    return [[T + spacing * i, str(tenths), "10"] for i, tenths in enumerate(targets)]


def kept(table, started):
    return ticket_target(CHAIN, started + ONE_HOUR, table)


class StartOfTheTicket(unittest.TestCase):
    def test_a_target_that_rises_while_the_ticket_runs_changes_nothing(self):
        table = rows(295, 297, 298)
        self.assertEqual(kept(table, T + 30), ("295", "10"))

    def test_a_target_that_falls_while_the_ticket_runs_changes_nothing(self):
        table = rows(297, 295, 290)
        self.assertEqual(kept(table, T + 30), ("297", "10"))

    def test_a_target_that_changes_twice_before_the_report_is_placed(self):
        table = rows(297, 295, 299, 301)
        self.assertEqual(kept(table, T + 599), ("297", "10"))
        self.assertEqual(kept(table, T + 600), ("295", "10"), "a ticket that starts on the second of a block starts on it")
        self.assertEqual(kept(table, T + 1250), ("299", "10"))

    def test_a_ticket_taken_in_advance_keeps_the_target_of_the_second_it_was_reserved(self):
        table = rows(297, 295, 293, 291, 289)
        reserved = T + 700  # reserved as the ticket before it starts, computed three blocks later
        self.assertEqual(kept(table, reserved), ("295", "10"))

    def test_an_earlier_deadline_reaches_one_ticket_length_and_no_further(self):
        table = rows(280, 285, 290, 295, 300, 305, 310)  # the tip at T + 3600
        tip = table[-1][0]
        self.assertEqual(ticket_target(CHAIN, tip, table), ("280", "10"), "one hour back: the easiest it can choose")
        self.assertEqual(ticket_target(CHAIN, tip - 1, table), ("310", "10"), "already over at the tip: judged on the tip")
        self.assertEqual(ticket_target(CHAIN, tip - 5000, table), ("310", "10"))

    def test_a_later_deadline_never_starts_above_the_tip(self):
        table = rows(297, 295)
        self.assertEqual(ticket_target(CHAIN, T + 10 ** 7, table), ("295", "10"))

    def test_a_start_the_rows_do_not_reach_is_left_to_the_node(self):
        table = rows(297, 295)
        self.assertIsNone(kept(table, T - 1), "started a second before the first row")
        self.assertIsNone(ticket_target(CHAIN, T + ONE_HOUR, []))
        self.assertIsNone(ticket_target(CHAIN, T + ONE_HOUR, None))
        late = rows(297, 295, spacing=3000)  # the tip fifty minutes after the first row
        self.assertIsNone(ticket_target(CHAIN, late[0][0] - 1 + ONE_HOUR, late), "started before the first row")

    def test_the_length_of_a_ticket_follows_the_two_hours(self):
        table = rows(280, 285, 290, 295, 300, 305, 310, 315, 320, 325, 330, 335, 340)  # two hours
        chain = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"
        tip = table[-1][0]
        self.assertEqual(ticket_target(chain, tip, table), ("310", "10"), "one hour while the two hours are not delivered")
        with mock.patch.dict(gold_chain_rules.TWO_HOURS_FROM, {chain: T - 86400}):
            self.assertEqual(ticket_target(chain, tip, table), ("280", "10"))

    def test_only_exact_rows_are_read(self):
        good = rows(297, 295)
        self.assertTrue(ticket_target_rows(good))
        for bad in (None, [], {}, [good[0], good[0]], [good[1], good[0]], [[T, 297, 10]], [[T, "297"]],
                    [[T, "297", "0"]], [[T, "0", "10"]], [[T, "-297", "10"]], [[T, "29.7", "1"]], [[float(T), "297", "10"]],
                    [[0, "297", "10"]], [(T, "297", "10")], good * 300, [[T, "9" * 81, "10"]]):
            self.assertFalse(ticket_target_rows(bad), bad if not bad or len(bad) < 5 else "too many")


class Sealing(unittest.TestCase):
    """compute_planned: the report is sealed with the target the nodes fix for the ticket."""

    def setUp(self):
        self.root = Path(self.enterContext(TemporaryDirectory()))
        self.client = SimpleNamespace(genesis=CHAIN)
        self.job = dict(assignment(CHAIN, 7), target_numerator="297", target_denominator="10", assigned_ticket="00",
                        issued_round=0)
        self.started = T + 30
        self.enterContext(mock.patch.object(light_ticket_cycle, "signed_ticket_hour",
                                            lambda genesis, proof: self.started + ONE_HOUR))

    def seal(self, number=7):
        job = dict(self.job, **{key: value for key, value in assignment(CHAIN, number).items()
                                if key not in ("target_numerator", "target_denominator")})
        cycle = LightTicketCycle(self.client, actor="owner", actor_script="owner", sign=None, state=self.root)
        work, root = cycle.compute_planned(job, engine)
        sealed = cycle._retained_report(work["ticket"], root)[1]
        return Fraction(int(sealed["target_numerator"]), int(sealed["target_denominator"]))

    def test_the_gap_between_two_targets_is_paid_once_whichever_way_the_target_moved(self):
        """Bench zero-doublon78, ticket 906: 29.618 found by a ticket begun at 29.7, its report taken at 29.5, paid
        neither as a Gold nor as a rosette. Under the rule the miner and Core judge it with the same target, that of
        the start: a rosette here, and a Gold for the ticket begun at 29.5 while the blocks ask 29.7 since."""
        gap = Fraction(29618, 1000)
        for number, (began, since) in enumerate(((297, 295), (295, 297)), 7):
            self.client.gold_ticket_targets = rows(began, since, since)
            self.client.gold_target_q16 = since * 65536 // 10  # what the next block asks
            sealed = self.seal(number)
            self.assertEqual(sealed, Fraction(began, 10))
            core = Fraction(*map(int, ticket_target(CHAIN, self.started + ONE_HOUR, self.client.gold_ticket_targets)))
            self.assertEqual(sealed, core, "the miner seals with the target Core fixes")
            gold, rosette = gap >= sealed, sealed - 3 <= gap < sealed
            self.assertEqual((gold, rosette), (began == 295, began == 297))
            self.assertNotEqual(gold, rosette, "a Gold or a rosette, never both, never neither")

    def test_before_the_rule_the_hole_is_still_closed_the_older_way(self):
        """No rows: the node is before the height of the rule. A target that fell is sealed (d3177eeb)."""
        self.client.gold_target_q16 = 295 * 65536 // 10
        self.assertLess(self.seal(), Fraction(297, 10))
        self.client.gold_ticket_targets = None
        self.assertLess(self.seal(8), Fraction(297, 10))

    def test_rows_that_do_not_reach_the_start_leave_the_target_given_with_the_ticket(self):
        self.client.gold_ticket_targets = rows(301, 302)
        self.started = T - 5
        self.assertEqual(self.seal(), Fraction(297, 10))

    def test_a_ticket_without_a_signed_hour_is_sealed_as_before(self):
        self.client.gold_ticket_targets = rows(301, 302)
        del self.job["assigned_ticket"]
        self.assertEqual(self.seal(), Fraction(297, 10))


class Told(node.WatchedHead):
    """The node reads the rows once a block and gives them with its status; the miner keeps the last ones."""

    def setUp(self):
        self.rows = rows(297, 295)
        call = node.Core.call

        def answering(core, method, args):
            if method == "getpgnstate":
                state = dict(bestblockhash=node.tip(core.height), merit_target_q16=29 * 65536)
                if self.rows is not None:
                    state["gold_ticket_targets"] = self.rows
                return state
            return call(core, method, args)
        node.Core.call = answering
        self.addCleanup(setattr, node.Core, "call", call)
        super().setUp()

    def told(self, expected):
        for _ in range(200):
            status = self.gateway.status()
            if status.get("gold_target_q16") and status.get("gold_ticket_targets") == expected:
                return True
            node.time.sleep(0.005)
        return False

    def test_the_node_gives_the_rows_of_its_tip(self):
        self.assertTrue(self.told(self.rows))
        self.rows = rows(297, 295, 293)
        self.core.mine()
        self.assertTrue(self.told(self.rows))

    def test_a_node_before_the_rule_or_with_strange_rows_gives_none(self):
        self.assertTrue(self.told(self.rows))
        for strange in (None, [[T, 297, 10]]):
            self.rows = strange
            self.core.mine()
            self.assertTrue(self.told(None))

    def test_the_miner_keeps_the_rows_of_the_last_status(self):
        client = LightWorkClient("https://offline.invalid", CHAIN, "1" * 64)
        client._head_seen(dict(ready=True, head_hash="cd" * 32, gold_ticket_targets=self.rows))
        self.assertEqual(client.gold_ticket_targets, self.rows)
        client._head_seen(dict(ready=True, head_hash="ce" * 32, gold_ticket_targets=[[T, 297, 10]]))
        self.assertIsNone(client.gold_ticket_targets)
        client._head_seen(dict(ready=True, head_hash="cf" * 32))
        self.assertIsNone(client.gold_ticket_targets, "a node that tells nothing is before the rule")


for _name in [name for name in dir(node.WatchedHead) if name.startswith("test")]:
    setattr(Told, _name, None)  # those run in test_noeud_millisecondes


class RelayLeavesTheJudgementToCore(unittest.TestCase):
    """A block then carries the target of its own Gold: the relay no longer drops a near miss on it."""

    def relay(self, height):
        gateway = SimpleNamespace(genesis=CHAIN, _call=lambda method, args: dict(merit_target_q16=30 * 65536, height=height))
        relay = CompactGoldRosettes.__new__(CompactGoldRosettes)
        relay.gateway = gateway
        return relay

    def test_from_the_block_before_the_height(self):
        rules = gold_chain_rules.replace(COLOUR_RULES, ticket_target_from=500)
        with mock.patch("compact_gold_rosettes.rules_for", lambda genesis: rules):
            self.assertEqual(self.relay(498)._target_q16("aa" * 32), 30 * 65536)
            self.assertIsNone(self.relay(499)._target_q16("aa" * 32), "a report seen on 499 enters 500 or later")
            self.assertIsNone(self.relay(500)._target_q16("aa" * 32))
        self.assertEqual(self.relay(10 ** 6)._target_q16("aa" * 32), 30 * 65536, "not delivered yet")


class AwardsScreen(unittest.TestCase):
    """The colour of a paid rosette is recomputed with the target of its ticket, which Core tells with the report: the
    header of a block carries the target of that block's own Gold."""

    def setUp(self):
        import horizon_range_awards
        import test_range_award_files
        self.awards, self.rpc = horizon_range_awards, test_range_award_files.Rpc()

    def told(self, target):
        original = self.rpc.call

        def call(method, params=()):
            page = original(method, params)
            if method == "getpgnworkview":
                page["reports"][0]["gold_target_q16"] = target
            return page
        self.rpc.call = call
        return list(self.awards.read_reports(self.rpc)[0].values())

    def test_the_target_core_tells_colours_the_rosette(self):
        kept = 295 * 65536 // 10
        first, second = self.told(kept)
        self.assertEqual((first["target"], second["target"]), (kept, None), "none before the height of the rule")
        lower, gap = 10 ** 20, 1354  # merit 29.40
        header = 306 * 65536 // 10
        colour = lambda report: self.awards.rosette(  # noqa: E731, as read_awards
            lower, gap, report.get("target") or header)
        self.assertEqual((colour(first), colour(second)), (self.awards.SILVER, self.awards.BRONZE))

    def test_a_strange_target_stops_the_reading(self):
        for strange in (0, "1933312", 3 * 65536, 65 * 65536, 29.5, True):
            with self.subTest(strange), self.assertRaises(ValueError):
                self.told(strange)
            self.rpc = __import__("test_range_award_files").Rpc()


class DeliveredTogether(unittest.TestCase):
    def test_the_engine_and_core_carry_the_same_height_and_it_is_off(self):
        engine_rules = (ROOT / "src/engine/gold/gold_chain_rules.py").read_text("utf-8")
        value = next(ast.literal_eval(item.value) for item in ast.parse(engine_rules).body
                     if isinstance(item, ast.Assign) and getattr(item.targets[0], "id", "") == "TICKET_TARGET_FROM_551F12D3")
        core = (CORE / "gold_chain_rules.h").read_text("utf-8")
        self.assertEqual(value, int(re.search(r"TicketTargetFrom551f12d3\{(\d+)\}", core)[1]))
        self.assertEqual(value, 0, "0 until the delivery sets both")
        self.assertEqual(COLOUR_RULES.ticket_target_from, value)
        self.assertFalse(COLOUR_RULES.ticket_target_active(10 ** 6))
        on = gold_chain_rules.replace(COLOUR_RULES, ticket_target_from=500)
        self.assertEqual([on.ticket_target_active(h) for h in (499, 500, None)], [False, True, False])

    def test_core_reads_the_start_as_the_engine(self):
        rule = (CORE / "gold_ticket_target.h").read_text("utf-8")
        self.assertIn("block->GetBlockTime() > start", rule, "the highest block not dated after the start")
        self.assertIn("int64_t(deadline) < parent.GetBlockTime()", rule, "already over: judged on the parent")
        self.assertIn("ReservedSecondsUntil(genesis, int64_t(deadline))", rule)


if __name__ == "__main__":
    unittest.main()
