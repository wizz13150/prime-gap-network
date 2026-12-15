"""M21. Exact admission outside a moving draw, with simulated Core and in-memory SQLite."""

from incident_ranges import Memory, exp
from relay_self_reservations import ReservationKind


class OutsideDraw(Memory):
    def shift(self, *, extra=False):
        self.new("lowest_unsearched")
        old = self.stage(exp.reservation(self.g.window[-1]))
        if extra:
            self.stage(exp.reservation(self.g.window[-2], exp.BOB))
        self.now = old.deadline
        self.g.tip = exp.BLOCK
        self.g.window = self.g.window[:-2]
        return old, exp.reservation(old.range, exp.BOB, self.now)

    def test_only_the_requested_range_is_reconciled_and_never_added_to_the_draw(self):
        old, fresh = self.shift(extra=True)
        observed = self.service.window(display_only=True)
        self.assertIn(old.range, self.service.open_ranges(observed, old.range))
        self.assertFalse(self.archive())
        result = self.service.deposit(dict(head_hash=self.g.tip, reservation=fresh.wire()))
        self.assertTrue(result["kept"])
        self.assertEqual([row[0] for row in self.archive()], [old.lease_wire()])
        self.assertEqual(self.store.spent(None), {old.range - 1})
        self.assertNotIn(old.range, self.service.window()[2])
        self.stage(fresh)

    def test_settled_or_closed_or_pending_audit_keeps_old_report(self):
        for reason in ("settled", "closed", "pending"):
            with self.subTest(reason=reason):
                self.empty_node(reason)
                self.now = exp.ISSUE
                old, fresh = self.shift()
                if reason == "settled":
                    self.settled.append(old.range)
                elif reason == "closed":
                    self.closed.add(old.range)
                else:
                    self.g.audits[old.request] = False
                with self.assertRaises(exp.InvalidScope):
                    self.stage(fresh)
                self.assertFalse(self.archive())
                self.assertEqual(self.store.spent(None), {old.range})

    def test_settled_since_relay_verification_is_not_delivered(self):
        old, fresh = self.shift()
        kind = ReservationKind(self.service)
        wire = kind.encode(fresh)
        self.assertIs(kind.verify(wire), True)
        self.g.tip = exp.FORK
        self.settled.append(old.range)
        with self.assertRaises(ValueError):
            kind.deliver(wire)
        self.assertFalse(self.store.live())

    def test_settlement_after_expiry_blocks_reissue_even_with_unpinned_archive(self):
        self.new("lowest_unsearched")
        old = self.stage(exp.reservation(self.g.window[-1]))
        self.now = old.deadline
        self.service.window()
        self.assertEqual([row[0] for row in self.archive()], [old.lease_wire()])
        self.assertNotIn(old.range, self.store.spent(None))
        # A different report was qualified later. The simulated claim RPC
        # still admits this non-Gold range, while the settled ledger excludes it.
        self.g.tip = exp.BLOCK
        self.settled.append(old.range)
        self.assertNotIn(old.range, self.service.open_ranges(self.service.window(), old.range))
        with self.assertRaises(exp.InvalidScope):
            self.stage(exp.reservation(old.range, exp.BOB, self.now))
        self.assertNotIn(old.range, self.store.spent(None))


class LegacyWindow(Memory):
    def test_only_admitted_unsettled_range_released_at_e_on_cached_tip(self):
        self.new(None)
        free, denied, pending, settled = [self.stage(exp.reservation(n)) for n in self.g.window[:4]]
        self.settled.append(settled.range)
        self.g.audits[pending.request] = False
        rpc = self.g._call

        def partial(method, args):
            result = rpc(method, args)
            if method == "getpgngoldticketplan" and len(args) == 6:
                # The older drawing list alone cannot justify archiving.
                result["self_admitted"] = [s for s in result["self_admitted"] if s != str(denied.range)]
            return result

        self.g._call = partial
        self.now = free.deadline - 1
        observed = self.service.window()
        self.assertIn(denied.range, observed[2])
        self.assertNotIn(settled.range, observed[2])
        self.assertFalse(self.archive())
        self.now = free.deadline
        self.assertEqual(self.service.window(display_only=True), observed)
        self.assertFalse(self.archive())
        self.assertEqual(self.service.window(), observed)
        self.assertEqual([row[0] for row in self.archive()], [free.lease_wire()])
        self.assertEqual(self.store.spent(None), {denied.range, pending.range, settled.range})

    def test_moving_admission_does_not_authorize_or_cache_release(self):
        self.new("frontier")
        old = self.stage(exp.reservation(self.g.window[0]))
        self.now = old.deadline
        rpc = self.g._call

        def moved(method, args):
            result = rpc(method, args)
            if method == "getpgngoldticketplan" and len(args) == 6:
                result["head_hash"] = exp.FORK
            return result

        self.g._call = moved
        with self.assertRaises(exp.CoreObservationError):
            self.service.window()
        self.assertFalse(self.archive())
        self.g._call = rpc
        self.service.window()
        self.assertEqual([row[0] for row in self.archive()], [old.lease_wire()])
