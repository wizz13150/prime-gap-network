"""M12: range identity survives new owners, missing hints, reboots and mixed Core versions."""
from unittest.mock import patch
import unittest

import test_expired_self_reports as expiry
from light_gateway import CoreObservationError, HeadChanged
from relay_self_reservations import LightDoor, ReservationKind
from self_reservations import HOUR, STALE

FIRST = 867  # ticket 868, not its request id or ledger key


class SettledRanges(unittest.TestCase):
    # Same SQLite schema, locks, signer, reports and in-memory restart as M11.
    setUp = expiry.Expiry.setUp
    restart = expiry.Expiry.restart
    stage = expiry.Expiry.stage
    archive = expiry.Expiry.archive
    payload = expiry.Expiry.payload

    def core(self, mode=None):
        self.g.mode = mode
        self.g.window = list(range(FIRST, FIRST + 1000))  # Core GoldSelfDrawList
        self.g.light_door = LightDoor(clock=lambda: self.now)
        self.pages, self.closed, self.settled = [], set(), [FIRST]
        self.mutate = lambda view: None
        call = self.g._call

        def rpc(method, args):
            if method == 'getpgnworkview':
                kind, offset, limit = args
                self.assertEqual((kind, limit), ('tickets', 100))
                self.pages.append(offset)
                leases = [dict(ticket_number=str(n+1), state='audits_passed', miner_script=expiry.BOB)
                          for n in self.settled[offset:offset+limit]]
                state = dict(genesis=self.g.genesis, bestblockhash=self.g.tip,
                             height=self.g._head()['head_height'], lease_offset=offset,
                             active_lease_count=len(self.settled), leases=leases)
                view = dict(schema='PGN_WORK_VIEW_V1', kind=kind, offset=offset, limit=limit, state=state)
                self.mutate(view)
                return view
            if method == 'getpgngoldticketplan':
                if len(args) == 6:
                    self.assertEqual(args[:5], [self.g.tip, None, False, False, None])
                    self.assertLessEqual(len(args[5]), 1024)
                    # Core admits even a qualified non-Gold claim outside the list.
                    return dict(head_hash=self.g.tip, self_admitted=[
                        n for n in args[5] if int(n) not in self.closed])
                state = call(method, args)
                state.update(self_window=400, self_reach=65536, self_top=str(FIRST+199))
                if self.g.mode is None:
                    del state['self_draw_from']
                omitted = self.closed.copy()
                if self.g.mode == 'lowest_unsearched':
                    omitted.update(self.settled)
                state['self_reservation_window'] = [str(n) for n in self.g.window if n not in omitted]
                return state
            return call(method, args)

        self.g._call = rpc
        self.draw = self.enterContext(patch.object(self.store.rng, 'choice', side_effect=min))

    def test_beta114_empty_store_last_page_multiple_owners_and_gold(self):
        self.core()
        self.closed.add(FIRST+1)
        self.settled = list(range(100)) + [FIRST, FIRST]
        self.assertEqual(self.service.reserve().range, FIRST+2)
        for args in self.draw.call_args_list:
            self.assertNotIn(FIRST, args.args[0])
            self.assertNotIn(FIRST+1, args.args[0])
        self.assertEqual(self.pages, [0, 100])
        self.assertEqual(self.service.reserve().range, FIRST+2)
        self.assertEqual(self.pages, [0, 100])

    def test_frontier_hint_cannot_be_a_substitute_for_the_ledger(self):
        self.core('frontier')
        with self.db:
            self.db.execute('INSERT INTO searched_hints VALUES (?,?)', (expiry.CHAIN, str(FIRST)))
        self.assertEqual(self.service.reserve().range, FIRST+1)
        self.assertEqual(self.pages, [0])

    def test_all_400_settled_continues_using_only_admitted_ranges(self):
        self.core()
        self.g.window = self.g.window[:400]  # a Core without the audit ledger lists self_window ranges
        self.settled = self.g.window[:]
        self.closed.add(FIRST+400)
        self.assertEqual(self.service.reserve().range, FIRST+401)
        self.assertEqual(self.pages, [0, 100, 200, 300])

    def test_light_offer_deposit_and_live_relay_do_not_reopen_settled_range(self):
        self.core()
        owner = expiry.BOB
        piece = expiry.reservation(FIRST, owner)
        self.assertTrue(self.store.receive(piece))
        offer = self.service.offer(dict(head_hash=self.g.tip, owner=owner, done=[]))
        self.assertEqual(offer['range'], str(FIRST+1))
        refused = self.service.deposit(dict(head_hash=self.g.tip, reservation=piece.wire()))
        self.assertEqual(refused['refusal'], 'closed')
        relay = ReservationKind(self.service)
        self.assertEqual(relay.verify(relay.encode(piece)), STALE)

    def test_certified_window_keeps_unlisted_live_ticket_until_settled(self):
        self.core('lowest_unsearched')
        self.settled = []
        first = self.service.reserve()
        self.assertEqual(first.range, FIRST)
        self.assertFalse(self.pages)
        self.g.tip = expiry.BLOCK
        self.g.window = self.g.window[1:]
        self.assertEqual(self.service.reserve(), first)
        self.g.tip = expiry.FORK
        self.settled.append(FIRST)
        self.assertEqual(self.service.reserve().range, FIRST+1)

    def test_gold_closes_live_range_even_before_audit(self):
        self.core()
        self.settled = []
        first = self.service.reserve()
        self.g.tip = expiry.BLOCK
        self.closed.add(first.range)
        self.assertEqual(self.service.reserve().range, FIRST+1)

    def test_expiry_never_recycles_settled_range_even_after_restart(self):
        self.core()
        old = self.stage(expiry.reservation(FIRST))
        self.now = old.deadline + HOUR
        self.restart()
        self.core()
        self.assertEqual(self.service.reserve().range, FIRST+1)
        self.assertFalse(self.archive())
        self.assertIn(FIRST, self.store.spent(None))

    def test_reorg_at_equal_height_invalidates_the_exclusion(self):
        self.core()
        self.g.tip = expiry.BLOCK
        self.assertEqual(min(self.service.window()[2]), FIRST+1)
        self.g.tip = expiry.FORK
        self.settled = []
        self.assertEqual(self.service.reserve().range, FIRST)
        self.assertEqual(self.pages, [0, 0])

    def test_partial_or_moving_page_never_draws_or_caches_a_prefix(self):
        self.core()
        self.settled = list(range(100)) + [FIRST]
        for field, value in (('bestblockhash', expiry.BLOCK), ('lease_offset', 0),
                             ('active_lease_count', 102), ('leases', []),
                             ('leases', [dict(ticket_number='0', state='audits_passed')]),
                             ('leases', [dict(ticket_number='1', state='assigned')])):
            def corrupt(view):
                if view['offset'] == 100:
                    view['state'][field] = value
            self.mutate = corrupt
            with self.subTest(field=field), self.assertRaises(
                    HeadChanged if field == 'bestblockhash' else CoreObservationError):
                self.service.reserve()
            self.assertFalse(self.store.live())
            self.draw.assert_not_called()
        self.mutate = lambda view: None
        self.assertEqual(self.service.reserve().range, FIRST+1)

    def test_tip_moves_during_local_signature_cannot_dispatch_old_reservation(self):
        self.core()
        self.settled = []
        def sign(owner, msg):
            self.g.tip = expiry.BLOCK
            self.settled = [FIRST]
            return expiry.sign(owner, msg)
        self.g.signer.sign = sign
        with self.assertRaises(HeadChanged):
            self.service.reserve()
        self.assertEqual(self.service.reserve().range, FIRST+1)


if __name__ == '__main__':
    unittest.main()
