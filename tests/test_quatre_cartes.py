"""At most four GPUs mine for one identity, all its computers together (Robert and Alex, 23 Dec 2026).

A signed reservation carries a card number (voie B). From FOUR_CARDS_FROM on it names one of four places, and a card
takes a place no other computer of the identity holds, instead of taking that computer's ticket for its own. The
doors, the nodes, their stores and the miner's client are the real ones; Core and the signatures are simulated."""
import ast
import itertools
import os
from pathlib import Path
import re
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

import test_light_miner_door_client as base  # sets the engine path
import light_work_client  # noqa: E402
import self_reservations  # noqa: E402
import test_fin_de_bail as lease_end  # noqa: E402
import test_relay_self_reservations as relay  # noqa: E402
import test_self_reservations as plain  # noqa: E402
import test_self_ticket_planned_work as own  # noqa: E402
from gold_chain_rules import SELF_RESERVATION_RULES  # noqa: E402
from light_work_client import CardPlaces, WorkIdentityFull, WorkPlaceShared, WorkServiceUnavailable  # noqa: E402
from self_reservations import (FIFTH, HOUR, STALE, PlaceHeld, SelfReservation, SelfReservations,  # noqa: E402
                               lane_request, reservation_challenge)

ROOT = Path(__file__).resolve().parent.parent
GENESIS = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"
FULL_TEXT = "This mining identity already has 4 GPUs mining."
_count = itertools.count(1)


def numbered(number):
    """A generation that names this card number."""
    return f"{number:02x}{next(_count):030x}"


def rule(case, chain, start):
    case.enterContext(mock.patch.dict(self_reservations.WORKER_TICKETS_FROM, {chain: 1}))
    case.enterContext(mock.patch.dict(self_reservations.FOUR_CARDS_FROM, {chain: start}))


# ------------------------------------------------------------------------------------------ Light Miners and doors
class Doors(base.ClientCase):
    RULE = 1

    def setUp(self):
        super().setUp()
        rule(self, base.CHAIN, self.RULE)
        self.cards = []
        self.addCleanup(lambda: [self.off(card) for card in self.cards])

    def pc(self, name, *doors, card=0):
        """One card of one computer, or the same one started again: its own folder, the identity of the others."""
        client = self.client(*doors)
        client.worker, client.card_root = card, self.folder / name
        client.rounds = client.card_root / (f"worker-{card}" if card else "") / "light" / "work-request-rounds"
        self.cards.append(client)
        return client

    def off(self, client):
        places = client.__dict__.get("_places")
        if places is not None:
            places.release()  # the end of the process does it

    def ask(self, client, number=0):
        with mock.patch.object(self, "state", lambda: client.rounds):
            return self.ticket(client, number)[1]

    def piece(self, work):
        return SelfReservation.from_lease(base.CHAIN, work["request_id"], int(work["range"]), base.MINER,
                                          work["assigned_ticket"])

    def numbers(self, *work):
        return [self.piece(item).worker for item in work]

    def report(self, client, work, *doors):
        for door in doors:
            base.door_base.DoorCase.report(door, base.MINER, int(work["range"]))
        for tickets in client._door_stores.values():
            tickets.reported(work["request_id"])
        client._ticket_finished(work["request_id"])

    def relay(self, source, target):
        """What the neighbour relay does with every ticket the source keeps."""
        verdicts = []
        for data in source.kind.pieces():
            verdicts.append(target.kind.verify(data))
            if verdicts[-1] is True and target.self_reservations.store.is_live(target.kind._piece(data), base.NOW) is False:
                target.kind.deliver(data)
        return verdicts


class BeforeTheRule(Doors):
    RULE = 0

    def test_two_computers_of_one_identity_compute_the_same_ticket(self):
        """The defect the rule ends, as it is today."""
        door = self.door()
        first, second = self.pc("one", door), self.pc("two", door)
        self.assertEqual(self.ask(first)["assigned_ticket"], self.ask(second)["assigned_ticket"])
        self.assertEqual(len(self.signed), 1)

    def test_nothing_changes_while_the_rule_is_off(self):
        door = self.door()
        cards = [self.pc("one", door, card=number) for number in (0, 1, 4, 7)]
        work = [self.ask(card, number) for card in cards for number in (0, 1)]
        self.assertEqual(self.numbers(*work), [0, 32, 1, 33, 4, 36, 7, 39])
        self.assertEqual(len({item["range"] for item in work}), 8)
        self.assertFalse((self.folder / "one" / "card-places").exists())
        self.assertEqual(self.numbers(self.ask(self.pc("one", door, card=4), 0)), [4])


class TwoComputers(Doors):
    def test_each_computer_computes_its_own_ticket(self):
        door = self.door()
        first, second = self.pc("one", door), self.pc("two", door)
        work = [self.ask(first, 0), self.ask(first, 1), self.ask(second, 0), self.ask(second, 1)]
        self.assertEqual(self.numbers(*work), [0, 32, 1, 33])
        self.assertEqual(len({item["range"] for item in work}), 4)
        # Asked again and again, each keeps its own.
        self.assertEqual([self.ask(first, 0), self.ask(second, 1)], [work[0], work[3]])
        self.assertEqual(len(self.signed), 4)
        # Their next tickets stay on their places.
        self.report(second, work[2], door)
        self.report(first, work[0], door)
        self.assertEqual(self.numbers(self.ask(second, 2), self.ask(first, 2)), [1, 0])

    def test_four_gpus_mine_and_the_fifth_waits(self):
        door = self.door()
        cards = [self.pc(name, door, card=card) for name, card in (("one", 0), ("one", 1), ("two", 0), ("three", 0))]
        work = [self.ask(card, number) for card in cards for number in (0, 1)]
        self.assertEqual(self.numbers(*work), [0, 32, 1, 33, 2, 34, 3, 35])
        self.assertEqual(len({item["range"] for item in work}), 8)
        fifth = self.pc("four", door)
        before = len(door.requests)
        with self.assertRaises(WorkIdentityFull) as refused:
            self.ask(fifth)
        self.assertEqual(str(refused.exception), FULL_TEXT)
        self.assertEqual(light_work_client.work_service_reason(refused.exception), FULL_TEXT)
        self.assertEqual(door.requests[before:], ["status"] + ["offer"] * 4, "one look at each place, then it waits")
        self.assertEqual(len(self.signed), 8, "it signed nothing")
        # A computer stops for good: its hours end, and the waiting card takes its place.
        self.now = base.NOW + HOUR + 1
        door.light_door = base.LightDoor(clock=lambda: self.now)
        with mock.patch.object(door.self_reservations.store, "clock", lambda: self.now):
            for card in cards[:3]:
                self.ask(card)
            self.assertEqual(self.numbers(self.ask(fifth)), [3])

    def test_a_restart_finds_its_own_two_tickets(self):
        door = self.door()
        self.ask(self.pc("one", door))
        second = self.pc("two", door)
        work = [self.ask(second, 0), self.ask(second, 1)]
        self.off(second)
        again = self.pc("two", door)
        self.assertEqual([self.ask(again, 0), self.ask(again, 1)], work)
        self.assertEqual(len(self.signed), 3)

    def test_a_ticket_kept_by_the_node_just_before_a_cut_is_not_lost(self):
        """The node kept it, its answer and the miner's own file never came: only the card's place knows it."""
        door = self.door()
        self.ask(self.pc("one", door))
        second = self.pc("two", door)
        work = self.ask(second)
        self.off(second)
        for path in (self.folder / "two" / "light").glob("light-reservations*.json"):
            path.unlink()
        self.assertEqual(self.ask(self.pc("two", door)), work)
        self.assertEqual(len(self.signed), 2)

    def test_a_refused_ticket_is_forgotten(self):
        door = self.door()
        card = self.pc("one", door)
        with mock.patch.object(door.self_reservations.store, "serve", lambda *a, **k: self_reservations.TAKEN), \
                self.assertRaises(WorkServiceUnavailable):
            self.ask(card)
        self.assertEqual(card._places.signed, {})
        self.assertEqual(self.numbers(self.ask(card)), [0])

    def test_two_cards_of_one_computer_never_share_a_place(self):
        door = self.door()
        self.ask(self.pc("other", door))  # place 0 is taken elsewhere
        cards = [self.pc("one", door, card=card) for card in (0, 1, 9)]
        work = [self.ask(card, number) for number in (0, 1) for card in cards]
        self.assertEqual(self.numbers(*work), [1, 2, 3, 33, 34, 35])
        self.assertEqual(len({item["range"] for item in work}), 6)
        # A card that is switched off keeps its place while its tickets live: another card of this computer waits.
        self.off(cards[2])
        with self.assertRaises(WorkIdentityFull):
            self.ask(self.pc("one", door, card=10))
        for item in (work[2], work[5]):
            self.report(cards[2], item, door)
        self.assertEqual(self.numbers(self.ask(self.pc("one", door, card=10))), [3])


class SameSecondAtTwoDoors(Doors):
    """Two computers take the same place at two nodes before the nodes tell each other."""

    def setUp(self):
        super().setUp()
        self.left, self.right = self.door("left"), self.door("right")
        self.first, self.second = self.pc("one", self.left), self.pc("two", self.right)

    def draws(self, first, second):
        """Both ask in the same seconds; the first one signs one second earlier."""
        with mock.patch.object(self.left.self_reservations.store, "draw", lambda *a, **k: first):
            one = self.ask(self.first)
        self.now = base.NOW + 1
        with mock.patch.object(self.right.self_reservations.store, "draw", lambda *a, **k: second):
            two = self.ask(self.second)
        self.assertEqual(self.numbers(one, two), [0, 0])
        return one, two

    def test_both_tickets_are_known_everywhere_and_the_second_computer_moves(self):
        one, two = self.draws(105, 106)
        self.assertEqual(self.relay(self.left, self.right), [True])
        self.assertIs(self.relay(self.right, self.left)[-1], True)
        for door in (self.left, self.right):
            store = door.self_reservations.store
            self.assertEqual(set(store.live(self.now)), {105, 106})
            self.assertEqual(store.held(base.MINER, self.now), self.piece(one), "the first one holds the place")
            # Nobody else draws either range.
            free = store.available(list(range(100, 110)), self.now, owner="0014" + "77" * 20)
            self.assertFalse({105, 106} & set(free))
            self.assertIs(store.is_live(self.piece(two), self.now), True)
        # The first computer goes on there. The second one finishes its ticket, takes no next one there, and moves.
        ahead = self.ask(self.first, 1)
        self.assertEqual(self.numbers(ahead), [32])
        with self.assertRaises(WorkPlaceShared):
            self.ask(self.second, 1)
        self.assertEqual(self.ask(self.second, 0), two)
        self.report(self.second, two, self.left, self.right)
        moved = self.ask(self.second, 1)
        self.assertEqual(self.numbers(moved), [33])
        self.assertEqual(len({item["range"] for item in (one, two, ahead, moved)}), 4)

    def test_the_same_range_drawn_twice_is_computed_once(self):
        one, two = self.draws(105, 105)
        # The first one travels to the other node: it holds the range there too. The second one is refused at the first.
        self.assertEqual(self.relay(self.left, self.right), [True])
        self.assertEqual(self.left.kind.verify(self.right.kind.encode(self.piece(two))), STALE)
        self.assertEqual(self.right.self_reservations.store.live(self.now)[105], self.piece(one))
        self.assertFalse(self.first.ticket_taken(self.piece(one)))
        self.assertEqual(self.second.ticket_taken(self.piece(two)), base.MINER)
        self.second.leave_ticket(self.piece(two))
        following = self.ask(self.second)
        self.assertEqual(self.numbers(following), [1])
        self.assertNotEqual(following["range"], "105")

    def test_a_ticket_kept_elsewhere_goes_on_at_a_node_that_knows_only_the_other_computer(self):
        one, two = self.draws(105, 106)
        self.off(self.second)
        moved = self.pc("two", self.left)  # its node is gone; this one never heard of its ticket
        self.assertEqual(self.ask(moved), two)
        self.assertEqual(self.left.self_reservations.store.held(base.MINER, self.now), self.piece(one))
        self.assertEqual(len(self.signed), 2)

    def test_a_third_ticket_on_the_place_is_not_kept(self):
        one, two = self.draws(105, 106)
        self.relay(self.right, self.left)
        store = self.left.self_reservations.store
        request = lane_request(base.CHAIN, base.CHAIN, 107)
        generation, deadline = numbered(0), base.NOW + 2 + HOUR
        challenge = reservation_challenge(base.CHAIN, request, 107, base.MINER, generation, deadline)
        third = SelfReservation(base.CHAIN, base.MINER, 107, request, deadline, generation,
                                base.sign(base.MINER, challenge))
        self.assertIs(store.receive(third, base.NOW + 2), False)
        with mock.patch.object(store, "clock", lambda: base.NOW + 2):
            self.assertIsNone(self.left.kind.verify(self.left.kind.encode(third)), "judged again later, no fault")


class OldNumbers(Doors):
    RULE = base.NOW + 100

    def test_a_ticket_of_an_old_number_ends_normally(self):
        door = self.door()
        card = self.pc("one", door, card=7)
        work = [self.ask(card, 0), self.ask(card, 1)]
        self.assertEqual(self.numbers(*work), [7, 39])
        self.at(200, door)  # the rule holds now
        self.assertEqual([self.ask(card, number)["assigned_ticket"] for number in (0, 1)],
                         [item["assigned_ticket"] for item in work])
        self.off(card)
        card = self.pc("one", door, card=7)
        self.assertEqual(self.ask(card, 0)["assigned_ticket"], work[0]["assigned_ticket"])
        self.report(card, work[0], door)
        following = self.ask(card, 2)
        self.assertEqual(self.numbers(following), [0])
        self.assertEqual(self.ask(card, 1)["assigned_ticket"], work[1]["assigned_ticket"])
        self.report(card, work[1], door)
        self.assertEqual(self.numbers(self.ask(card, 3)), [32])

    def test_a_card_never_takes_the_old_ticket_of_a_sibling(self):
        door = self.door()
        zero, seven = self.pc("one", door), self.pc("one", door, card=7)
        work = self.ask(zero)
        self.at(200, door)
        self.assertEqual(self.numbers(self.ask(seven)), [1])
        self.assertEqual(self.ask(zero)["assigned_ticket"], work["assigned_ticket"])


# ------------------------------------------------------------------------------------------------ the nodes' store
class Store(unittest.TestCase):
    def setUp(self):
        self.folder = self.enterContext(tempfile.TemporaryDirectory())
        rule(self, plain.CHAIN, plain.NOW)

    def store(self, name="node"):
        return SelfReservations(os.path.join(self.folder, name + ".sqlite"), plain.CHAIN, plain.fake_verify,
                                rules=SELF_RESERVATION_RULES, clock=lambda: plain.NOW)

    def test_a_fifth_number_is_refused_without_a_fault(self):
        store = self.store()
        for number in range(64):
            late = plain.piece(plain.OWNER_ONE, 1000 + number, plain.NOW + HOUR, numbered(number))
            early = plain.piece(plain.OWNER_ONE, 1000 + number, plain.NOW + HOUR - 1, numbered(number))
            place = number % 32 < 4
            self.assertIs(store.judge(late, plain.NOW), True if place else STALE)
            self.assertIs(store.judge(early, plain.NOW), True, "signed before the rule")
            self.assertEqual(store.serve(late, plain.NOW, open_ranges=set(range(1000, 1064)), strangers=99),
                             True if place else FIFTH)
        self.assertEqual(len(store.live(plain.NOW)), 8)

    def test_a_door_keeps_the_first_ticket_of_a_number(self):
        store = self.store()
        first, second = (plain.piece(plain.OWNER_ONE, number, plain.NOW + HOUR, numbered(2)) for number in (1000, 1001))
        self.assertIs(store.serve(first, plain.NOW, open_ranges={1000, 1001}, strangers=9), True)
        self.assertEqual(store.serve(second, plain.NOW, open_ranges={1000, 1001}, strangers=9), self_reservations.HELD)

    def test_an_hour_never_moves_later(self):
        store = self.store()
        first = plain.piece(plain.OWNER_ONE, 1000, plain.NOW + HOUR, numbered(0))
        self.assertIs(store.receive(first, plain.NOW), True)
        again = plain.piece(plain.OWNER_ONE, 1000, plain.NOW + HOUR + 60, numbered(0))
        self.assertIs(store.receive(again, plain.NOW + 60), STALE)
        self.assertEqual(store.live(plain.NOW + 60), {1000: first})


# --------------------------------------------------------------------------------- full nodes with their own card
class OwnNodes(unittest.TestCase):
    node = relay.RelaySelfReservationTest.node
    OWNER = lease_end.OWNER_ONE

    def setUp(self):
        self.enterContext(mock.patch.object(relay, "fake_sign", lease_end.fake_sign))
        self.enterContext(mock.patch.object(relay, "fake_verify", lease_end.fake_verify))
        relay.RelaySelfReservationTest.setUp(self)
        for module in (own.planned_work_gateway, light_work_client):
            self.enterContext(mock.patch.object(module, "rules_for", lambda genesis: SELF_RESERVATION_RULES))
        self.enterContext(mock.patch.object(light_work_client, "time", lambda: relay.NOW))
        self.enterContext(mock.patch.object(own.planned_work_gateway, "time", lambda: relay.NOW))
        self.clients = []
        self.addCleanup(lambda: [c._places.release() for c in self.clients if c.__dict__.get("_places")])

    def pc(self, name):
        """A full node and what its own cards ask: the real gateway, service, store and client."""
        gateway, service, kind = self.node(name, self.OWNER)
        node = own.gateway()
        node.ticket_assignments, node.self_reservations = gateway.ticket_assignments, service

        def lane(method, args):
            piece = next(p for p in service.store.live(relay.NOW).values() if p.lease_wire() == args[13])
            return dict(verified_head=own.HEAD, verified_height=9, genesis=own.CHAIN, anchor=own.CHAIN,
                        ticket_id="f6" * 32, request_id=piece.request, range=str(piece.range), start="10", end="20")
        node._call = lane

        def planned_work(anchor, script, number, head, *, gateway=None, worker=0, **options):
            from loopback_http import work_operation_result
            payload = dict(anchor=anchor, actor_script=script, round=number, head_hash=head, **options)
            status, answer = work_operation_result(node.planned_work, dict(payload, worker=worker) if worker else payload)
            if answer.get("error") == "identity_place_held":
                raise light_work_client._PlaceHeld()
            if answer.get("error") == "identity_place_shared":
                raise WorkPlaceShared("shared")
            self.assertEqual(status, 200, answer)
            return dict(answer["work"], assigned_ticket=args_of(service, answer["work"]))

        def args_of(service, work):
            return service.store.live(relay.NOW)[int(work["range"])].lease_wire()

        def card(number=0):
            client = light_work_client.LightWorkClient("https://127.0.0.1:1", own.CHAIN, base.PIN)
            client._owned_work, client.worker, client.card_root = "own node", number, Path(self.folder) / name
            status = dict(genesis=own.CHAIN, head_hash=own.HEAD, head_height=9, ready=True, early_gold_audits=True,
                          ticket_plan=dict(anchor=own.CHAIN, gold_plan_active=True))
            client._status_observation = lambda **options: (status, "own node")
            client.planned_work = planned_work
            self.clients.append(client)
            return client
        return SimpleNamespace(service=service, kind=kind, card=card, store=service.store)

    def ask(self, client, number=0):
        quote = client.observe_planned_work(
            own.CHAIN, self.OWNER, number, engine_contract=True, require_active_gold_plan=True,
            ticket_signer=lambda challenge: lease_end.fake_sign(self.OWNER, challenge))
        return SelfReservation.from_lease(own.CHAIN, quote["request_id"], int(quote["range"]), self.OWNER,
                                          quote["assigned_ticket"])

    def tell(self, source, target):
        for data in source.kind.pieces():
            if target.kind.verify(data) is True and not target.store.is_live(target.kind._piece(data), relay.NOW):
                target.kind.deliver(data)

    def test_before_the_rule_a_node_takes_the_ticket_its_twin_signed(self):
        """The defect the rule ends, as it is today between two full nodes of one identity."""
        here, there = self.pc("here"), self.pc("there")
        piece = there.service.reserve(relay.NOW)
        self.tell(there, here)
        self.assertEqual(here.service.reserve(relay.NOW), piece)

    def test_a_node_computes_only_what_it_signed(self):
        rule(self, own.CHAIN, 1)
        here, there = self.pc("here"), self.pc("there")
        first = there.card()
        present, following = self.ask(first, 0), self.ask(first, 1)
        self.assertEqual((present.worker, following.worker), (0, 32))
        self.tell(there, here)
        with self.assertRaises(PlaceHeld):
            here.store.reserve(relay.Signer(self.OWNER), list(range(100, 500)), lambda n: "", relay.NOW)
        second = here.card()
        mine = [self.ask(second, 0), self.ask(second, 1)]
        self.assertEqual([piece.worker for piece in mine], [1, 33])
        self.assertEqual(len({piece.range for piece in (present, following, *mine)}), 4)
        # Both nodes and their cards start again: each finds its own.
        second._places.release()
        again = self.pc("here").card()
        self.assertEqual([self.ask(again, 0), self.ask(again, 1)], mine)
        self.assertEqual([self.ask(first, 0), self.ask(first, 1)], [present, following])

    def test_four_cards_on_two_nodes_and_no_fifth(self):
        rule(self, own.CHAIN, 1)
        here, there = self.pc("here"), self.pc("there")
        found = [self.ask(here.card(number)) for number in (0, 1, 6)]
        self.tell(here, there)
        found.append(self.ask(there.card()))
        self.tell(there, here)
        self.assertEqual([piece.worker for piece in found], [0, 1, 2, 3])
        self.assertEqual(len({piece.range for piece in found}), 4)
        for pc, number in ((there, 1), (here, 7)):
            with self.assertRaises(WorkIdentityFull) as refused:
                self.ask(pc.card(number))
            self.assertEqual(str(refused.exception), FULL_TEXT)

    def test_the_same_place_taken_at_both_nodes_at_once(self):
        rule(self, own.CHAIN, 1)
        here, there = self.pc("here"), self.pc("there")
        cards = here.card(), there.card()
        with mock.patch.object(here.store, "draw", lambda *a, **k: 150):
            mine = self.ask(cards[0])
        with mock.patch.object(there.store, "draw", lambda *a, **k: 151):
            theirs = self.ask(cards[1])
        self.tell(here, there)
        self.tell(there, here)
        for pc in (here, there):
            self.assertEqual(set(pc.store.live(relay.NOW)), {150, 151})
        self.assertEqual([self.ask(cards[0]), self.ask(cards[1])], [mine, theirs], "each goes on with its own")
        (winner, first), (loser, second) = sorted(zip(cards, (mine, theirs)), key=lambda row: row[1].rank())
        self.assertEqual(self.ask(winner, 1).worker, 32)
        with self.assertRaises(WorkPlaceShared):
            self.ask(loser, 1)
        for pc in (here, there):
            lease_end.stage_report(pc.store, second)
        self.assertEqual(self.ask(loser, 1).worker, 33)


# ---------------------------------------------------------------------------------------------- the card's own file
class Places(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        rule(self, plain.CHAIN, 1)

    def places(self, card):
        places = CardPlaces(self.root, card, plain.CHAIN, plain.OWNER_ONE)
        self.addCleanup(places.release)
        return places

    def test_the_lock_ends_with_the_card(self):
        zero, one = self.places(0), self.places(1)
        self.assertTrue(zero.take(0, plain.NOW))
        self.assertFalse(one.take(0, plain.NOW))
        zero.release()
        self.assertTrue(one.take(0, plain.NOW))

    def test_a_damaged_or_foreign_file_names_no_ticket(self):
        zero = self.places(0)
        zero.take(2, plain.NOW)
        zero.signs(plain.piece(plain.OWNER_ONE, 1000, plain.NOW + HOUR, numbered(2)), plain.NOW)
        self.assertEqual((self.places(0).place, len(self.places(0).signed)), (2, 1))
        self.assertEqual(CardPlaces(self.root, 0, plain.CHAIN, plain.OWNER_TWO).signed, {})
        path = self.root / "card-places" / "card-0.json"
        for damaged in (b"", b"[]", path.read_bytes()[:-20]):
            path.write_bytes(damaged)
            self.assertEqual((self.places(0).place, self.places(0).signed), (None, {}))

    def test_finished_tickets_leave_the_file_at_their_hour(self):
        zero = self.places(0)
        zero.signs(plain.piece(plain.OWNER_ONE, 1000, plain.NOW + HOUR, numbered(0)), plain.NOW)
        zero.signs(plain.piece(plain.OWNER_ONE, 1001, plain.NOW + 3 * HOUR, numbered(0)), plain.NOW + 2 * HOUR)
        self.assertEqual([row[0:1] + row[3:] for row in self.places(0).signed.values()], [[0, False]])


class TheFifthCardWaits(unittest.TestCase):
    def test_it_takes_no_audit_and_asks_less_and_less_often(self):
        import light_ticket_cycle as cycle
        waits, said, handoff = [], [], mock.Mock()
        client = SimpleNamespace(genesis=plain.CHAIN, status=lambda: {
            "ready": True, "head_hash": "c3" * 32, "ticket_plan": {"anchor": plain.CHAIN}})
        miner = cycle.LightTicketCycle(client, actor="a", actor_script=plain.OWNER_ONE, sign=None,
                                       state=Path(self.enterContext(tempfile.TemporaryDirectory())),
                                       on_unassigned=said.append)

        def full(*args, **options):
            raise WorkIdentityFull()
        with mock.patch.object(miner, "stream_planned", full), \
                mock.patch.object(cycle, "_wait_to_retry", lambda seconds, *a: waits.append(seconds)):
            miner._stream_gold_plans(plain.CHAIN, 0, None, lambda: len(waits) >= 7, audit_handoff=handoff,
                                     publish_report=None, observe_plan=None, submit_audit=None)
        self.assertEqual(waits, [1.0, 2.0, 4.0, 8.0, 15.0, 15.0, 15.0])
        self.assertEqual(said, [FULL_TEXT])
        handoff.try_one.assert_not_called()
        handoff.compute.assert_not_called()
        self.assertEqual(handoff.follow_own_reports.call_count, 7)  # its earlier Golds are still followed


class Delivery(unittest.TestCase):
    def test_the_engine_core_and_horizon_have_the_same_time(self):
        source = (ROOT / "src/engine/gold/self_reservations.py").read_text("utf-8")
        engine = next(ast.literal_eval(node.value) for node in ast.parse(source).body
                      if isinstance(node, ast.Assign) and getattr(node.targets[0], "id", "") == "FOUR_CARDS_FROM")
        core = (ROOT / "wallet/riecoin-core-upstream-v2606/src/pgn/gold_chain_rules.h").read_text("utf-8")
        screen = (ROOT / "src/app/horizon_card_workers.h").read_text("utf-8")
        table = screen.split("fourCardsActivations[] = {", 1)[1].split("};", 1)[0]
        self.assertEqual(engine, {GENESIS: int(re.search(r"FourCardsFrom551f12d3\{(\d+)\}", core)[1])})
        self.assertEqual(engine, {genesis: int(at) for genesis, at in re.findall(r'\{"([0-9a-f]{64})",\s*(\d+)\}', table)})
        self.assertIn(FULL_TEXT, screen)
        self.assertEqual(WorkIdentityFull.TEXT, FULL_TEXT)


if __name__ == "__main__":
    unittest.main()
