"""F20. Keep the owner selected by the local reservation store through dispatch."""
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import test_expired_self_reports as exp
import test_light_miner_door_client as door
import test_settled_draw as draw
import light_work_client
import planned_work_gateway as gw
from light_gateway import HeadChanged
from self_reservations import HOUR, SelfReservation, lane_request, reservation_challenge

RANGE = 1419
NOW = exp.ISSUE
CHAIN = exp.CHAIN


class Dispatch(unittest.TestCase):
    restart = exp.Expiry.restart
    core = draw.SettledRanges.core

    def setUp(self):
        self.enterContext(patch.object(exp, "ANCHOR", CHAIN))
        exp.Expiry.setUp(self)
        self.core()
        self.g.window = [RANGE, RANGE + 1]
        self.settled = []
        self.g.signer.sign, self.g.signer.verify = door.sign, door.verify
        self.store.verify = door.verify
        self.g.early_audit_challenges = object()
        self.g.gold_audit_centiles_at = lambda head: 8
        self.g.atomic_reads = True
        self.g.publication_quotes = False
        self.g.initial_plan = None
        self.enterContext(patch.object(gw, "time", lambda: self.now))
        self.enterContext(patch.object(light_work_client, "time", lambda: self.now))
        self.temp = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.arrival = lambda: None
        rpc = self.g._call

        def preview(method, args):
            if method != "pgnpreviewticketlane":
                return rpc(method, args)
            self.arrival()
            lease = args[13] if isinstance(args, list) else args["assigned_ticket"]
            number = int.from_bytes(bytes.fromhex(lease)[-8:], "little")
            request = lane_request(CHAIN, CHAIN, number)
            ticket = door._tagged_hash("PGN/TICKET-LANE-TICKET/1", door._id(request))
            start = 150000000000000000000 + number * 250000000000000
            return dict(verified_head=self.g.tip, verified_height=439, genesis=CHAIN, anchor=CHAIN,
                        request_id=request, ticket_id=ticket, ticket=door._id(ticket).hex(),
                        range=str(number), start=str(start), end=str(start + 250000000000000))
        self.g._call = preview

    def piece(self, owner, issue):
        request = lane_request(CHAIN, CHAIN, RANGE)
        self.assertTrue(request.startswith('40ec5a58'))
        nonce = f'{issue:032x}'
        signature = door.sign(owner, reservation_challenge(CHAIN, request, RANGE, owner, nonce, issue + HOUR))
        return SelfReservation(CHAIN, owner, RANGE, request, issue + HOUR, nonce, signature)

    def arrive(self, issued):
        piece = self.piece(exp.BOB, issued)
        self.assertIs(self.store.receive(piece, self.now), True)
        self.arrival = lambda: None

    def local(self):
        challenge = gw.early_ticket_challenge(CHAIN, CHAIN, 0, self.g.tip, exp.ALICE)
        return gw.PlannedWorkGateway.planned_work(self.g, dict(
            anchor=CHAIN, actor_script=exp.ALICE, round=0, head_hash=self.g.tip, engine_contract=True,
            ticket_authorization=door.sign(exp.ALICE, challenge)))["work"]

    def test_full_must_not_dispatch_lost_range_after_preview(self):
        self.arrival = lambda: self.arrive(NOW - 1)
        with self.assertRaises(HeadChanged):
            self.local()
        self.assertEqual(self.store.held(exp.BOB, NOW).range, RANGE)
        self.assertEqual(self.local()["range"], str(RANGE + 1))

    def test_direct_resolution_also_observes_winner(self):
        self.arrival = lambda: self.arrive(NOW - 1)
        with self.assertRaises(HeadChanged):
            self.service.ticket(NOW)
        self.assertEqual(self.service.ticket(NOW)[0].range, RANGE + 1)

    def test_assignment_ends_after_preview_crosses_signed_deadline(self):
        self.arrival = lambda: setattr(self, "now", NOW + HOUR)
        with self.assertRaises(HeadChanged):
            self.local()
        self.assertIsNone(self.store.held(exp.ALICE))

    def test_changed_tip_at_delivery_must_not_release_a_just_settled_ticket(self):
        # Core can finish its preview correctly, then receive a block before delivery.
        original = self.g._call
        def finish(method, args):
            value = original(method, args)
            if method == 'pgnpreviewticketlane':
                self.g.tip = exp.BLOCK
                self.settled = [RANGE]
            return value
        self.g._call = finish
        with self.assertRaises(HeadChanged):
            self.local()
        self.assertEqual(self.local()["range"], str(RANGE + 1))

    def test_lower_rank_remains_on_its_original_hour(self):
        first = self.service.reserve(NOW)
        self.now += 1
        self.arrival = lambda: self.arrive(self.now)
        work = self.local()
        self.assertEqual(work['assigned_ticket'], first.lease_wire())
        self.assertEqual(work['ticket_hour_left'], HOUR - 1)

    def light(self, piece, *, completed=None):
        client = light_work_client.LightWorkClient("https://127.0.0.1:1", CHAIN, door.PIN)
        state = client._door_state(self.temp, door.MINER)
        if completed is not None:
            state.keep(completed, CHAIN)
            state.spend(completed.range)
        if piece is not None:
            state.keep(piece, CHAIN)
        def exchange(gateway, route, payload, head, key):
            action = self.service.deposit if key == 'reservation' else self.service.offer
            return action(payload), gateway
        client._door_exchange = exchange
        def quote(anchor, owner, round_index, head, *, assigned_ticket, **options):
            return gw.PlannedWorkGateway.planned_work(self.g, dict(anchor=anchor, actor_script=owner,
                round=round_index, head_hash=head, assigned_ticket=assigned_ticket, engine_contract=True))['work']
        client.planned_work = quote
        return client._door_planned_work(self.g._head(), CHAIN, door.MINER,
            lambda challenge: door.sign(door.MINER, challenge), self.temp, {})

    def test_light_changed_door_knows_earlier_occupant(self):
        signed = self.piece(door.MINER, NOW)
        self.arrive(NOW - 1)
        self.assertEqual(self.light(signed)["range"], str(RANGE + 1))

    def test_light_restart_finishes_the_work_it_already_started(self):
        """Review of 16 Dec 2026: "taken" says the range is occupied at this door, not who came first."""
        signed = self.piece(door.MINER, NOW)
        (Path(self.temp) / "tickets" / signed.ticket_hex()).mkdir(parents=True)
        self.arrive(NOW + 1)  # a door that had forgotten the first reservation
        self.now += 55
        work = self.light(signed)
        self.assertEqual(work["assigned_ticket"], signed.lease_wire())
        self.assertEqual(work["ticket_hour_left"], HOUR - 55)

    def test_light_never_goes_back_to_a_ticket_it_gave_up(self):
        signed = self.piece(door.MINER, NOW)
        (Path(self.temp) / "tickets" / signed.ticket_hex()).mkdir(parents=True)
        self.arrive(NOW - 1)
        client = light_work_client.LightWorkClient("https://127.0.0.1:1", CHAIN, door.PIN)
        client._door_state(self.temp, door.MINER).keep(signed, CHAIN)
        client.leave_ticket(signed)
        self.assertIsNone(client._door_state(self.temp, door.MINER).current(CHAIN, NOW))
        self.assertIn(str(RANGE), client._door_state(self.temp, door.MINER).done)

    def test_light_gave_up_then_meets_a_node_that_knows_no_rival(self):
        """It goes on with its ticket and its hour instead of waiting for a report nobody will send."""
        signed = self.piece(door.MINER, NOW)
        self.assertIs(self.store.receive(signed, NOW), True)
        (Path(self.temp) / "tickets" / signed.ticket_hex()).mkdir(parents=True)
        for later in (56, 120):
            with self.subTest(later=later):
                self.now = NOW + later
                first = light_work_client.LightWorkClient("https://127.0.0.1:1", CHAIN, door.PIN)
                first._door_state(self.temp, door.MINER).keep(signed, CHAIN)
                first.leave_ticket(signed)
                work = self.light(None)  # another process: what was given up is read back from the disk
                self.assertEqual(work["assigned_ticket"], signed.lease_wire())
                self.assertEqual(work["ticket_hour_left"], HOUR - later)

    def test_started_work_keeps_the_earliest_signed_hour(self):
        earliest, later = self.piece(door.MINER, NOW - 1), self.piece(door.MINER, NOW)
        (Path(self.temp) / "tickets" / later.ticket_hex()).mkdir(parents=True)
        self.assertIs(self.store.receive(earliest, NOW), True)
        self.now = NOW + 55
        work = self.light(later)
        self.assertEqual((work["assigned_ticket"], work["ticket_hour_left"]), (earliest.lease_wire(), HOUR - 56))

    def test_return_to_door_holding_finished_ticket_does_not_block_next_one(self):
        first = self.piece(door.MINER, NOW-1)
        self.assertIs(self.store.receive(first, NOW), True)
        number, nonce, deadline = RANGE + 1, f'{NOW:032x}', NOW + HOUR
        request = lane_request(CHAIN, CHAIN, number)
        signature = door.sign(door.MINER, reservation_challenge(
            CHAIN, request, number, door.MINER, nonce, deadline))
        second = SelfReservation(CHAIN, door.MINER, number, request, deadline, nonce, signature)
        self.now += 1
        quote = self.light(second, completed=first)
        self.assertEqual(quote["assigned_ticket"], second.lease_wire())
        self.assertEqual(quote["ticket_hour_left"], HOUR-1)

    def test_late_light_fallback_without_rival_preserves_the_signed_hour(self):
        signed = self.piece(door.MINER, NOW)
        self.now += 900
        work = self.light(signed)
        self.assertEqual(work["assigned_ticket"], signed.lease_wire())
        self.assertEqual(work["ticket_hour_left"], HOUR - 900)

    def test_late_light_fallback_is_not_a_licence_to_repeat_a_known_range(self):
        signed = self.piece(door.MINER, NOW)
        self.arrive(NOW - 1)
        self.now += 900
        self.assertEqual(self.light(signed)["range"], str(RANGE + 1))

    def test_self_owner_two_generations_keep_earliest_signed_deadline(self):
        earliest = self.piece(door.MINER, NOW-1)
        later = self.piece(door.MINER, NOW)
        self.assertIs(self.store.receive(earliest, NOW), True)
        for age in (1, 900):
            with self.subTest(age=age):
                self.now = NOW + age
                work = self.light(later)
                self.assertEqual(work["assigned_ticket"], earliest.lease_wire())
                self.assertEqual(work["ticket_hour_left"], HOUR-age-1)

    def test_change_door_cannot_extend_original_hour(self):
        original = self.piece(door.MINER, NOW-1)
        self.assertIs(self.store.receive(self.piece(door.MINER, NOW), NOW), True)
        self.now += 1
        work = self.light(original)
        self.assertEqual(work["assigned_ticket"], original.lease_wire())
        self.assertEqual(work["ticket_hour_left"], HOUR-2)


if __name__ == "__main__":
    unittest.main()
