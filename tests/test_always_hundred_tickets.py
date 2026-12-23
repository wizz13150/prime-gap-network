"""Alex, 16 Dec 2026: a ticket that is taken is replaced at once. 100 tickets are always available
(500 since 23 Dec 2026: Robert and Alex, self_reservations.POOL).

Real store, real service, real signatures of the shared fixture; Core is simulated by test_settled_draw."""
import sqlite3
import unittest
from contextlib import closing

import test_expired_self_reports as expiry
import test_settled_draw as draw
from horizon_core_rpc import CoreRpcError
from light_gateway import CoreObservationError, HeadChanged
from self_reservations import HOUR, POOL, lane_request

FIRST = draw.FIRST


class AlwaysHundred(unittest.TestCase):
    setUp = expiry.Expiry.setUp
    restart = expiry.Expiry.restart
    stage = expiry.Expiry.stage
    archive = expiry.Expiry.archive
    payload = expiry.Expiry.payload

    def network(self, taken, *, settled=(), mode="lowest_unsearched"):
        """A chain with the ranges of taken under a live reservation of as many other miners."""
        draw.SettledRanges.core(self, mode)
        self.settled = list(settled) or [FIRST]
        self.asked = []
        call = self.g._call

        def rpc(method, args):
            if method == "getpgngoldticketplan" and len(args) == 6:
                self.asked.append(len(args[5]))
            return call(method, args)

        self.g._call = rpc
        self.take(taken)

    def take(self, numbers):
        with closing(sqlite3.connect(self.store.path)) as db, db:
            db.executemany("""INSERT INTO self_reservations
                (genesis,owner,range,request,deadline,generation,signature,received,local) VALUES (?,?,?,?,?,?,?,?,0)""",
                [(expiry.CHAIN, "0014" + f"{number:040x}", str(number), f"{number:064x}", self.now + HOUR - 1,
                  f"{number:032x}", "00", self.now) for number in numbers])

    def admitting(self, judge):
        """Core's answer about the ranges past its list, judged by judge(range number, number of the question)."""
        call, questions = self.g._call, []

        def rpc(method, args):
            if method == "getpgngoldticketplan" and len(args) == 6:
                questions.append(args[5])
                return dict(head_hash=self.g.tip, self_admitted=[n for n in args[5] if judge(int(n), len(questions))])
            return call(method, args)

        self.g._call = rpc
        return questions

    def pool(self):
        """The list the next ticket was really chosen from."""
        return self.draw.call_args.args[0]

    def node(self, miners):
        taken = range(FIRST + 1, FIRST + 1 + miners)
        self.network(taken)
        piece = self.service.reserve()
        self.assertEqual(self.pool(), list(range(FIRST + 1 + miners, FIRST + 1 + miners + POOL)))
        self.assertNotIn(piece.range, taken)
        self.assertEqual(self.service.reserve(), piece, "the ticket and its hour are kept")

    def light(self, miners):
        self.network(range(FIRST + 1, FIRST + 1 + miners))
        self.g.light_door = draw.LightDoor(clock=lambda: self.now)
        offered = self.service.offer(dict(head_hash=self.g.tip, owner=expiry.BOB, done=[]))
        self.assertEqual(len(self.pool()), POOL)
        piece = expiry.reservation(int(offered["range"]), expiry.BOB, self.now)
        self.assertEqual(piece.request, offered["request"])
        self.assertTrue(self.service.deposit(dict(head_hash=self.g.tip, reservation=piece.wire()))["kept"])

    def test_each_taken_ticket_is_replaced_at_once(self):
        self.network(())
        before = self.store.available(self.service.window()[2], self.now, owner=expiry.BOB)[:POOL]
        for number in before[:400]:
            self.take([number])
            after = self.store.available(self.service.window()[2], self.now, owner=expiry.BOB)[:POOL]
            self.assertEqual(len(after), POOL)
            self.assertEqual(after, before[1:] + [before[-1] + 1])
            before = after

    def test_settled_and_closed_ranges_past_the_list_are_never_drawn(self):
        far = FIRST + 1000
        self.network(range(FIRST + 1, FIRST + 1000), settled=[FIRST, far, far + 1])
        self.closed.add(far + 2)
        self.service.reserve()
        self.assertEqual(self.pool(), list(range(far + 3, far + 3 + POOL)))

    def test_reported_ranges_do_not_shrink_the_pool(self):
        self.network(())
        for number in range(FIRST + 1, FIRST + 31):
            self.stage(expiry.reservation(number, "0014" + f"{number:040x}", self.now))
        self.service.reserve()
        self.assertEqual(len(self.pool()), POOL)
        self.assertEqual(self.pool()[0], FIRST + 31)

    def test_small_network_asks_core_nothing_more(self):
        self.network(range(FIRST + 1, FIRST + 91))
        self.service.reserve()
        self.assertEqual(self.asked, [])

    def test_the_chain_reach_still_bounds_the_draw(self):
        """Fewer than 500 only when the chain itself has no other range left: its whole reach was read."""
        self.network(range(FIRST + 1, FIRST + 1000))
        questions = self.admitting(lambda number, _: number < FIRST + 1040)
        self.service.reserve()
        self.assertEqual(self.pool(), list(range(FIRST + 1000, FIRST + 1040)))
        asked = {int(n) for page in questions for n in page}
        self.assertGreaterEqual(max(asked), FIRST + 65536)

    def test_a_list_far_below_the_highest_gold_still_finds_100(self):
        """Core lists from the lowest range nobody searched: its 1,000 ranges can all lie far below the highest Gold."""
        self.far_below()
        self.service.reserve()
        self.assertEqual(len(self.pool()), POOL)

    def test_a_light_miner_finds_100_when_the_list_is_far_below_the_highest_gold(self):
        self.far_below()
        self.g.light_door = draw.LightDoor(clock=lambda: self.now)
        self.service.offer(dict(head_hash=self.g.tip, owner=expiry.BOB, done=[]))
        self.assertEqual(len(self.pool()), POOL)

    def test_a_slow_answer_about_an_older_head_changes_nothing(self):
        """Another thread's answer for the previous head lands between this head's list and the draw."""
        self.far_below()
        observed = self.service.window()
        call, tip = self.g._call, self.g.tip
        self.g._call = lambda method, args: dict(call(method, [tip, *args[1:]]), head_hash=args[0], self_top=str(FIRST))
        self.service._read_window({"head_hash": "0e" * 32})
        self.g._call = call
        self.assertEqual(self.service.window(), observed)
        self.service.reserve()
        self.assertEqual(len(self.pool()), POOL)

    def test_a_lost_bound_is_read_again_with_its_list(self):
        self.far_below()
        self.service.window()
        self.service._tops.clear()
        with self.assertRaises(HeadChanged):
            self.service.reserve()
        self.service.reserve()
        self.assertEqual(len(self.pool()), POOL)

    def far_below(self):
        self.network(range(FIRST + 1, FIRST + 602))
        top, call = FIRST + 200_000, self.g._call

        def rpc(method, args):
            if method == "getpgngoldticketplan" and len(args) == 6:
                return dict(head_hash=self.g.tip, self_admitted=[n for n in args[5] if int(n) > top])
            state = call(method, args)
            if method == "getpgngoldticketplan":
                state["self_top"] = str(top)
            return state

        self.g._call = rpc

    def test_a_neighbours_reservation_never_holds_back_a_live_ticket(self):
        self.network(range(FIRST + 1, FIRST + 11))
        self.g.light_door = draw.LightDoor(clock=lambda: self.now)
        piece = self.service.reserve()
        offered = self.service.offer(dict(head_hash=self.g.tip, owner=expiry.BOB, done=[]))
        light = expiry.reservation(int(offered["range"]), expiry.BOB, self.now)
        self.assertTrue(self.service.deposit(dict(head_hash=self.g.tip, reservation=light.wire()))["kept"])
        self.take([FIRST + 1900])  # a neighbour's ticket past the list: Core must be asked about it
        self.service._admitted = (None, {})
        call = self.g._call

        def rpc(method, args):
            if method == "getpgngoldticketplan" and len(args) == 6:
                raise CoreRpcError(-28, "busy")
            return call(method, args)

        self.g._call = rpc
        self.assertEqual(self.service.reserve(), piece)
        self.assertEqual(self.service.offer(dict(head_hash=self.g.tip, owner=expiry.BOB, done=[]))["held"], light.wire())

    # The four shortages the review of 16 Dec 2026 reproduced (99 tickets, then none).
    def test_a_core_error_never_shrinks_the_pool(self):
        self.network(range(FIRST + 1, FIRST + 602))
        call, failing = self.g._call, [True]

        def rpc(method, args):
            if failing[0] and method == "getpgngoldticketplan" and len(args) == 6:
                raise CoreRpcError(-28, "busy")
            return call(method, args)

        self.g._call = rpc
        with self.assertRaises((CoreRpcError, CoreObservationError)):
            self.service.reserve()
        self.draw.assert_not_called()
        failing[0] = False
        self.service.reserve()
        self.assertEqual(len(self.pool()), POOL)

    def test_a_core_error_never_takes_a_live_ticket_away(self):
        self.network(range(FIRST + 1, FIRST + 601))
        piece = self.service.reserve()
        self.take(n for n in range(FIRST + 601, FIRST + 1000) if n != piece.range)
        self.service._beyond = (None, {})
        call = self.g._call

        def rpc(method, args):
            if method == "getpgngoldticketplan" and len(args) == 6:
                raise CoreRpcError(-28, "busy")
            return call(method, args)

        self.g._call = rpc
        self.assertEqual(self.service.reserve(), piece)

    def closed_page(self, miners):
        self.network(range(FIRST + 1, FIRST + 1 + miners))
        self.admitting(lambda number, _: number >= FIRST + 1000 + 2 * 1024)
        self.service.reserve()
        self.assertEqual(len(self.pool()), POOL)

    def test_a_closed_page_is_not_the_end_of_the_chain(self):
        self.closed_page(601)

    def test_a_closed_page_after_a_full_list_is_not_the_end_of_the_chain(self):
        self.closed_page(999)

    def test_a_ticket_taken_between_the_count_and_the_draw_is_replaced(self):
        self.network(range(FIRST + 1, FIRST + 601))
        available, calls = self.store.available, []

        def racing(*args, **kwargs):
            if not calls:
                calls.append(1)
                self.take([FIRST + 601])  # another miner, at the last moment
            return available(*args, **kwargs)

        self.store.available = racing
        self.service.reserve()
        self.assertEqual(self.pool(), list(range(FIRST + 602, FIRST + 602 + POOL)))

    def test_an_expired_report_past_the_list_returns_to_the_pool(self):
        self.network(range(FIRST + 1, FIRST + 1000))
        far = FIRST + 1003
        self.stage(expiry.reservation(far, "0014" + f"{far:040x}", self.now))
        self.service.reserve()
        self.assertNotIn(far, self.pool())
        self.now += HOUR + 1
        with closing(sqlite3.connect(self.store.path)) as db, db:
            db.execute("DELETE FROM self_reservations")
        self.take(range(FIRST + 1, FIRST + 1000))
        self.service.reserve()
        self.assertIn(far, self.pool())
        self.assertEqual(len(self.pool()), POOL)

    def test_expired_tickets_come_back_to_the_pool_at_their_hour(self):
        self.network(range(FIRST + 1, FIRST + 601))
        window = self.service.window()[2]
        self.now += HOUR - 2
        self.assertNotIn(FIRST + 1, self.store.available(window, self.now, owner=expiry.BOB))
        self.now += 1
        self.assertIn(FIRST + 1, self.store.available(window, self.now, owner=expiry.BOB)[:POOL])


# One test each: the shared fixture opens one in-memory database per test.
for count in (0, 1, 499, 500, 501, 599, 600, 999, 1000, 1500, 3000):
    setattr(AlwaysHundred, f"test_node_draws_among_500_with_{count}_miners", lambda self, n=count: self.node(n))
for count in (500, 1000, 1500):
    setattr(AlwaysHundred, f"test_light_miner_draws_among_500_with_{count}_miners", lambda self, n=count: self.light(n))


if __name__ == "__main__":
    unittest.main()
