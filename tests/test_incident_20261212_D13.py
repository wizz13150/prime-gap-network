"""D13. Signed deadline after a delayed relay and restart of both stores."""
from unittest.mock import patch

from incident_deadlines import ClockCase, E, cycle, exp
from relay_self_reservations import ReservationKind, STALE


class DelayedRelay(ClockCase):
    def test_D13_seventeen_minutes_clock_step_restart_and_relay(self):
        walls = [exp.ISSUE, exp.ISSUE + 17 * 60]

        def peer(i):
            gateway = exp.Gateway(self.home / f"peer{i}.sqlite", lambda: walls[i])
            gateway.signer.script = (exp.ALICE, exp.BOB)[i]
            gateway.window = [26]
            return gateway.service

        sender, receiver = peer(0), peer(1)
        ticket = sender.reserve()
        self.assertEqual(ticket.deadline, E)
        tx, rx = ReservationKind(sender), ReservationKind(receiver)
        data, = tx.pieces()
        self.assertIs(rx.verify(data), True)
        rx.deliver(data)
        self.assertEqual(receiver.store.live()[26], ticket)
        # Work was sent at issue time. Its relative timer is now 17 minutes too generous.
        offer = dict(ticket=ticket.request, request=ticket.request, genesis=ticket.genesis,
                     assigned_ticket=ticket.lease_wire(), ticket_hour_left=3600)
        root = self.home / "miner"
        miner, stop = self.stream(exp.CHAIN, offer, walls[1], 500, root, interrupt=True)
        self.assertEqual(stop, 500 + 2580)
        path = cycle.compact_report_path(root, ticket.request)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(cycle.canonical_bytes(offer))
        # Wall clock jumps back during computation. Persist E from this signed generation.
        walls[1] -= 121
        with patch.object(cycle, "time", return_value=walls[1]), patch.object(cycle, "monotonic", return_value=501):
            self.assertTrue(miner._remember_ticket_hour(ticket.request, stop))
        self.assertEqual(cycle.read_state(path)["ticket_hour_ends"], E)

        sender, receiver = peer(0), peer(1)
        walls[:] = [E - 1, E - 1]
        resent, = ReservationKind(receiver).pieces()
        self.assertEqual(resent, data)
        self.assertIs(ReservationKind(sender).verify(resent), True)
        for service in (sender, receiver):
            self.assertEqual(service.store.live()[26].deadline, E)
        self.assertEqual(sender.reserve(), ticket)
        resumed, stop = self.stream(exp.CHAIN, offer, walls[1], 7, root)
        self.assertEqual(stop, 8)
        self.assertTrue(resumed._remember_ticket_hour(ticket.request, stop))
        self.assertEqual(cycle.read_state(path)["ticket_hour_ends"], E)
        for now in (E, E + 1):
            walls[:] = [now, now]
            for service in (sender, receiver):
                self.assertFalse(service.store.live())
                self.assertEqual(ReservationKind(service).verify(data), STALE)
