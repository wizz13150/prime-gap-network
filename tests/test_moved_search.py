"""Robert and Alex, 23 Dec 2026: the search goes back to 1.48e20 on the same chain, drawn among 500 tickets."""
import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src" / "engine" / "gold"), str(ROOT / "src" / "protocol"),
                str(ROOT / "src" / "engine" / "runtime_host")]
import gold_chain_rules as rules  # noqa: E402
from light_owned_progress import _display_ticket_number  # noqa: E402
from self_reservations import POOL  # noqa: E402

CHAIN = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"
ORIGIN, WIDTH = 148 * 10 ** 18, 25 * 10 ** 13
CORE = ROOT / "wallet" / "riecoin-core-upstream-v2606" / "src" / "pgn" / "gold_chain_rules.h"


class MovedSearch(unittest.TestCase):
    def setUp(self):
        self.rules = rules.rules_for(CHAIN)

    def test_ticket_one_starts_the_new_place_and_the_old_ones_follow(self):
        shown = self.rules.ticket_number
        self.assertEqual((shown(5000), shown(12999), shown(0), shown(3293), shown(4093)), (1, 8000, 8001, 11294, 12094))
        self.assertEqual(ORIGIN + (shown(0) - 1) * WIDTH, 150 * 10 ** 18)
        self.assertEqual(ORIGIN + (shown(4000) - 1) * WIDTH, 151 * 10 ** 18)

    def test_number_and_range_are_inverse_and_never_shared(self):
        numbers = [self.rules.ticket_number(n) for n in range(13_000)]
        self.assertEqual(len(set(numbers)), 13_000)
        self.assertEqual([self.rules.ticket_range(n) for n in numbers], list(range(13_000)))
        for wrong in (0, -1, "1", None, True):
            self.assertRaises(ValueError, self.rules.ticket_range, wrong)

    def test_another_chain_keeps_its_numbers(self):
        other = rules.rules_for("0" * 64)
        self.assertEqual((other.ticket_number(0), other.ticket_range(1), other.ticket_number(9999)), (1, 0, 10_000))
        self.assertEqual((_display_ticket_number("3293"), _display_ticket_number("5000", CHAIN)), ("3294", "1"))

    def test_same_values_in_core(self):
        text = CORE.read_text(encoding="utf-8")
        core = [int(re.search(name + r"551f12d3\{(\d+)\}", text)[1])
                for name in ("TicketMoveFrom", "TicketMoveBack", "TicketClosedFirst", "TicketClosedFrom")]
        self.assertEqual(core, [self.rules.ticket_move_from, self.rules.ticket_move_back,
                                self.rules.ticket_closed_first, self.rules.ticket_closed_from])

    def test_the_list_of_core_holds_the_whole_pool(self):
        self.assertEqual(POOL, 500)
        self.assertGreater(int(re.search(r"GoldSelfDrawList\{(\d+)\}", CORE.read_text(encoding="utf-8"))[1]), POOL)


if __name__ == "__main__":
    unittest.main()
