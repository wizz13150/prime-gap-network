"""A reserved ticket, and an audit whose search began, last two hours instead of one (Alex, 23 Dec 2026).

One rule for all, gold_chain_rules.reserved_seconds: what starts at the change or later lasts two hours, what started
before keeps its hour. A signed reservation carries its end only: its length is read back from it."""
from dataclasses import replace
from pathlib import Path
from unittest.mock import patch
import ast
import json
import re
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
from test_self_reservations import CHAIN, COLOUR_GENESIS, NOW, OWNER_ONE, OWNER_TWO, Signer, fake_verify, piece, request_for  # noqa: E402
import gold_chain_rules as rules  # noqa: E402
from gold_chain_rules import COLOUR_RULES, ONE_HOUR, SELF_RESERVATION_RULES, TWO_HOURS, reserved_seconds, reserved_seconds_until  # noqa: E402
from self_reservations import AHEAD, BACKDATED, SKEW, STALE, SelfReservations  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
CORE = ROOT / "wallet" / "riecoin-core-upstream-v2606" / "src" / "pgn" / "gold_chain_rules.h"
WINDOW = list(range(1000, 1100))


def changed_at(second):
    return patch.dict(rules.TWO_HOURS_FROM, {CHAIN: second})


class TwoHours(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder, self.count = Path(folder.name), 0

    def store(self):
        self.count += 1
        return SelfReservations(str(self.folder / f"node{self.count}.sqlite"), CHAIN, fake_verify,
                                rules=SELF_RESERVATION_RULES, clock=lambda: NOW)

    def serve(self, held, now=NOW):
        return self.store().serve(held, now, open_ranges=None, strangers=20)

    def test_a_length_is_read_back_from_its_end(self):
        with changed_at(NOW):
            for start, length in ((NOW - ONE_HOUR, ONE_HOUR), (NOW - 1, ONE_HOUR), (NOW, TWO_HOURS), (NOW + 99, TWO_HOURS)):
                self.assertEqual(reserved_seconds(CHAIN, start), length)
                self.assertEqual(reserved_seconds_until(CHAIN, start + length), length)
                self.assertEqual(piece(OWNER_ONE, 1000, start + length).issued, start)
        for genesis in (CHAIN, "00" * 32):  # no change delivered: one hour, whatever the time
            self.assertEqual((reserved_seconds(genesis, NOW), reserved_seconds_until(genesis, NOW)), (ONE_HOUR,) * 2)

    def test_a_ticket_reserved_after_the_change_is_held_two_hours_everywhere(self):
        with changed_at(NOW):
            home, neighbour = self.store(), self.store()
            held = home.reserve(Signer(OWNER_ONE), WINDOW, request_for, NOW)
            self.assertEqual((held.issued, held.deadline), (NOW, NOW + TWO_HOURS))
            self.assertIs(neighbour.receive(held, NOW + 5), True)
            self.assertIs(self.serve(held), True)
            for store in (home, neighbour):
                self.assertEqual(store.live(NOW + TWO_HOURS - 1), {held.range: held})
                self.assertEqual(store.live(NOW + TWO_HOURS), {})
            # Its end never moves: asked again an hour and a half later, the same ticket comes back.
            self.assertEqual(home.reserve(Signer(OWNER_ONE), WINDOW, request_for, NOW + 5400), held)

    def test_a_ticket_reserved_before_the_change_keeps_its_hour(self):
        with changed_at(NOW):
            home, neighbour = self.store(), self.store()
            held = home.reserve(Signer(OWNER_ONE), WINDOW, request_for, NOW - 1)
            self.assertEqual(held.deadline, NOW - 1 + ONE_HOUR)
            self.assertIs(neighbour.receive(held, NOW + 60), True)
            self.assertEqual(home.live(NOW + ONE_HOUR - 2), {held.range: held})
            self.assertEqual((home.live(NOW + ONE_HOUR - 1), neighbour.live(NOW + ONE_HOUR - 1)), ({}, {}))
            # It came first: a ticket of two hours on the same range never displaces it, in either order.
            later = piece(OWNER_TWO, held.range, NOW + TWO_HOURS)
            for order in ((held, later), (later, held)):
                store = self.store()
                for each in order:
                    store.receive(each, NOW)
                self.assertEqual(store.live(NOW)[held.range], held)

    def test_an_older_horizon_is_refused_after_the_change(self):
        with changed_at(NOW):
            for start in (NOW, NOW + ONE_HOUR, NOW + 9 * ONE_HOUR):  # it still signs one hour
                self.assertEqual(self.serve(piece(OWNER_ONE, 1000, start + ONE_HOUR), start), BACKDATED)
        # The other way round, a full node without the change refuses two hours: it reads them as signed ahead.
        two_hours = piece(OWNER_ONE, 1000, NOW + TWO_HOURS)
        self.assertEqual(self.serve(two_hours), AHEAD)
        self.assertIs(self.store().receive(two_hours, NOW), False)

    def test_an_old_ticket_never_displaces_a_known_one(self):
        with changed_at(NOW - 9 * ONE_HOUR):
            store, late = self.store(), NOW + 3 * SKEW
            held = piece(OWNER_ONE, 1000, NOW + TWO_HOURS)
            self.assertIs(store.receive(held, NOW), True)
            self.assertEqual(store.receive(piece(OWNER_TWO, 1000, NOW + TWO_HOURS - 1), late), STALE)
            self.assertEqual(store.live(late)[1000], held)

    def test_a_search_is_held_two_hours(self):
        import autonomous_rounds as ar
        from types import SimpleNamespace
        with changed_at(NOW):
            rounds = ar.AutonomousRounds.__new__(ar.AutonomousRounds)
            rounds.service = SimpleNamespace(genesis=CHAIN)
            self.assertEqual((rounds._held_for(NOW - 1), rounds._held_for(NOW)), (ONE_HOUR, TWO_HOURS))

    def test_a_restarted_miner_goes_on_with_its_search_for_two_hours(self):
        import autonomous_rounds as ar
        from types import SimpleNamespace
        report = SimpleNamespace(request="ab" * 32, identity=b"\1" * 32)
        task = SimpleNamespace(job=SimpleNamespace(draw=SimpleNamespace(report=report)), slot=0)
        with changed_at(NOW), \
                patch.object(ar.time, "time", lambda: clock[0]):
            worker, clock = SimpleNamespace(client=SimpleNamespace(genesis=CHAIN), cycle=SimpleNamespace(
                script=OWNER_ONE, outbox=SimpleNamespace(root=self.folder))), [NOW]
            self.assertEqual(ar._search_second(worker, task), (NOW, None))
            clock[0] = NOW + TWO_HOURS - 1
            self.assertEqual(ar._search_second(worker, task)[0], NOW)
            clock[0] = NOW + TWO_HOURS
            self.assertEqual(ar._search_second(worker, task), (NOW + TWO_HOURS, None))

    def test_audits_up_to_twelve_blocks_below_their_report_from_the_height(self):
        wide = replace(COLOUR_RULES, long_prior_anchor_from=100)
        for claim, reach in ((99, 6), (100, 12), (5000, 12)):
            self.assertTrue(wide.prior_anchor_allowed(claim, claim - reach))
            self.assertFalse(wide.prior_anchor_allowed(claim, claim - reach - 1) or wide.prior_anchor_allowed(claim, claim))
        self.assertFalse(COLOUR_RULES.prior_anchor_allowed(100, 93) if not COLOUR_RULES.long_prior_anchor_from else False)

    def test_horizon_the_engine_and_core_change_together(self):
        # The delivered values, read from the sources: other tests change the imported ones.
        engine = (ROOT / "src/engine/gold/gold_chain_rules.py").read_text("utf-8")
        values = {node.targets[0].id: ast.literal_eval(node.value) for node in ast.parse(engine).body
                  if isinstance(node, ast.Assign) and getattr(node.targets[0], "id", "") in (
                      "TWO_HOURS_FROM", "LONG_PRIOR_ANCHOR_FROM_551F12D3", "LONG_PRIOR_ANCHOR_REACH")}
        core, screen = CORE.read_text("utf-8"), (ROOT / "src/wallet/ticket_lease.h").read_text("utf-8")
        read = lambda text, name: int(re.search(name + r"(?:\{| = )(\d+)", text)[1])  # noqa: E731
        self.assertEqual(values["TWO_HOURS_FROM"], {COLOUR_GENESIS: read(core, "TwoHoursFrom551f12d3")})
        self.assertEqual(read(core, "TwoHoursFrom551f12d3"), read(screen, "TwoHoursFrom"))
        self.assertEqual(values["LONG_PRIOR_ANCHOR_FROM_551F12D3"], read(core, "LongPriorAnchorFrom551f12d3"))
        self.assertEqual(values["LONG_PRIOR_ANCHOR_REACH"], read(core, "LongPriorAnchorReach"))
        # Both or neither: two hours without the longer reach would have audits done again.
        self.assertEqual(bool(values["TWO_HOURS_FROM"][COLOUR_GENESIS]), bool(values["LONG_PRIOR_ANCHOR_FROM_551F12D3"]))


if __name__ == "__main__":
    unittest.main()
