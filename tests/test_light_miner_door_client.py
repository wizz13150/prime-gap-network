"""Return of the Light Miner on the issuer-free chain: the miner's side of the door dialogue.

A Light Miner alone has no Core: it reads the head from a full node, asks it for a free range, signs its
own reservation, deposits it, and gets its planned work with that reservation as its ticket. End to end
here over HTTP against the real gateway code (loopback handler, PlannedWorkGateway, the reservation
store); only Core is a fake.

1. The first ticket takes four exchanges (status, offer, deposit, planned work) and one signature.
2. The hour is the miner's: the same piece and the same E at every new request, after a restart, with
   another full node, and when the file is lost (the full node hands the held piece back).
3. Once its report is staged the miner takes its next ticket; ranges it computed are never drawn again.
4. What the miner checks itself: the request id of the offered range, the plan, the ticket returned
   byte for byte, its clock against the full node's. A lying full node gets no signature.
5. A full node that does not serve Light Miners is not asked; a full node's own miner is unchanged.
6. The saved file: another key, another chain or a damaged file is never taken for a ticket.
"""
from base64 import b64encode
from contextlib import ExitStack
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys
import tempfile
from threading import Thread
import unittest
from unittest import mock

sys.dont_write_bytecode = True
TESTS = Path(__file__).resolve().parent
sys.path.insert(0, str(TESTS))
import test_light_door as door_base  # noqa: E402  (the door: real gateway code over a fake Core)
import test_open_audit_handoff as handoff  # noqa: E402  (PlainConnection: the gateway TLS is not under test)
import gold_chain_rules  # noqa: E402
import light_work_client  # noqa: E402
import open_ticket_assignments  # noqa: E402
import planned_work_gateway  # noqa: E402
import relay_self_reservations  # noqa: E402
import self_reservations  # noqa: E402
from gold_chain_rules import SELF_RESERVATION_RULES, rules_for  # noqa: E402
from light_work_client import (DOOR_DONE_RANGES, LightReservations, LightWorkClient, WorkClockDiffers,  # noqa: E402
                               WorkConnectionError, WorkServiceUnavailable)
from loopback_http import LoopbackHttpHarness  # noqa: E402
from relay_self_reservations import DOOR_SCHEMA, RESERVATION, LightDoor, add_self_reservation_kind  # noqa: E402
from self_reservations import HOUR, SKEW, SelfReservation, lane_request  # noqa: E402
from ticket_intent import _id, _tagged_hash  # noqa: E402

CHAIN, HEAD, NOW = door_base.CHAIN, door_base.HEAD, door_base.NOW
ANCHOR = CHAIN  # the plan of an issuer-free chain is anchored at its genesis
NODE = door_base.NODE
MINER = "0014" + "11" * 20
PIN = handoff.PIN


def sign(actor, challenge):
    """A native signature is base64: the lease the miner sends carries its raw bytes."""
    return b64encode(sha256((actor + "|" + challenge).encode()).digest() * 2 + b"\x01").decode("ascii")


def verify(actor, signature, challenge):
    return signature == sign(actor, challenge)


class Signer:
    def __init__(self, script):
        self.script, self.chain = script, CHAIN
        self.sign, self.verify = sign, verify


class Door(door_base.Gateway):
    """A full node that serves Light Miners: the door routes, /v1/status and /v1/planned-work, over a fake Core
    that resolves a signed reservation as Core does (range, request and ticket ids from the lease)."""

    def __init__(self, folder, name, **options):
        super().__init__(folder, name, **options)
        signer = Signer(NODE)
        self.ticket_assignments = open_ticket_assignments.OpenTicketAssignments(
            self.database, signer, epoch_issuer=signer, clock=lambda: NOW)
        self.archive_free_gold, self.atomic_reads = True, True
        self.initial_plan, self.publication_quotes = None, False
        self.early_audit_challenges = mock.Mock()
        self.gold_audit_centiles_at = lambda head: 4
        self.serves, self.requests = True, []
        self.lanes = []

    def status(self):
        self.requests.append("status")
        packet = {"schema": "PGN_LIGHT_STATUS_V1", "genesis": CHAIN, "head_hash": self.head, "head_height": 900,
                  "ready": True, "archive_free_gold": True, "early_gold_audits": True,
                  "ticket_plan": {"anchor": ANCHOR, "anchor_height": 0}, "ticket_plan_rounds": 400,
                  "work_issuer": NODE, "work_issuer_ready": True}
        if self.serves and getattr(self, "light_door", None) is not None:
            packet["light_door"] = True
        return packet

    def self_reservation_offer(self, payload):
        self.requests.append("offer")
        return super().self_reservation_offer(payload)

    def self_reservation(self, payload):
        self.requests.append("deposit")
        return super().self_reservation(payload)

    def planned_work(self, payload, **options):
        self.requests.append("planned-work")
        return super().planned_work(payload, **options)

    def _call(self, method, params):
        if method == "getpgngoldticketplan":
            return {"head_hash": self.head, "anchor": ANCHOR, "ticket_rule": "self_reservation", "self_window": 400,
                    "self_reservation_window": list(self.window)}
        if method == "pgnpreviewticketlane":
            lease = bytes.fromhex(params[13])
            number = struct.unpack("<Q", lease[-8:])[0]
            assert params[2] == MINER and params[3] == 0 and params[10] == self.head
            self.lanes.append(number)
            request = lane_request(CHAIN, ANCHOR, number)
            ticket = _tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request))
            return {"verified_head": self.head, "verified_height": 900, "genesis": CHAIN, "anchor": ANCHOR,
                    "request_id": request, "ticket_id": ticket, "ticket": _id(ticket).hex(), "range": str(number),
                    "start": str(1000 * number), "end": str(1000 * number + 1000),
                    "target_numerator": "6", "target_denominator": "1"}
        return super()._call(method, params)


class ClientCase(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        free = lambda genesis: SELF_RESERVATION_RULES if genesis == CHAIN else rules_for(genesis)  # noqa: E731
        import open_audit_draw
        for module in (open_ticket_assignments, relay_self_reservations, self_reservations, open_audit_draw,
                       planned_work_gateway, light_work_client):
            stack.enter_context(mock.patch.object(module, "rules_for", free))
        stack.enter_context(mock.patch.object(light_work_client, "HTTPSConnection", handoff.PlainConnection))
        stack.enter_context(mock.patch.object(light_work_client, "certificate_key_pin", lambda certificate: PIN))
        self.now = NOW
        stack.enter_context(mock.patch.object(light_work_client, "time", lambda: self.now))
        self.folder = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        self.signed = []

    def door(self, name="door", *, serving=True, **options):
        gateway = Door(str(self.folder), name, **options)
        relay = door_base.Relay()
        add_self_reservation_kind(relay, gateway)
        gateway.kind = relay.kinds[RESERVATION]
        if serving:
            gateway.light_door = LightDoor(clock=lambda: NOW)
        server = LoopbackHttpHarness(gateway)
        thread = Thread(target=server.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
        thread.start()
        self.addCleanup(thread.join, 5)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        gateway.origin = f"https://127.0.0.1:{server.server_port}"
        return gateway

    def client(self, *doors, **options):
        first, *others = doors
        return LightWorkClient(first.origin, CHAIN, PIN, fallbacks=[(door.origin, PIN) for door in others], **options)

    def miner_sign(self, challenge):
        self.signed.append(challenge)
        return sign(MINER, challenge)

    def state(self):
        folder = self.folder / "miner" / "report-outbox"
        return folder / "work-request-rounds"

    def ticket(self, client, round_index=0):
        return client.observe_planned_work(ANCHOR, MINER, round_index, include_head=True, engine_contract=True,
                                           require_active_gold_plan=True, ticket_signer=self.miner_sign,
                                           route_root=self.state())

    def at(self, seconds, *doors):
        """Later, on the miner's clock and on the full nodes' clocks."""
        self.now = NOW + seconds
        for door in doors:
            door.light_door = LightDoor(door.light_door.strangers, clock=lambda: NOW + seconds)

    def saved(self):
        return json.loads((self.state().parent / LightReservations.NAME).read_text(encoding="ascii"))

    def held(self, door):
        return door.self_reservations.store.held(MINER, NOW)


class FirstTicket(ClientCase):
    def test_four_exchanges_and_one_signature(self):
        door = self.door()
        client = self.client(door)
        self.assertTrue(client.door_dialogue)
        head, work = self.ticket(client)
        self.assertEqual(head, HEAD)
        self.assertEqual(door.requests, ["status", "offer", "deposit", "planned-work"])
        self.assertEqual(len(self.signed), 1, "the miner signs its reservation, nothing else")
        piece = self.held(door)
        self.assertEqual((piece.owner, piece.deadline), (MINER, NOW + HOUR))
        self.assertTrue(verify(MINER, piece.signature, piece.challenge()))
        self.assertEqual(self.signed[0], piece.challenge())
        self.assertEqual(work["assigned_ticket"], piece.lease_wire(), "the ticket is the miner's own signed piece")
        self.assertEqual((work["range"], work["request_id"], work["issued_round"]),
                         (str(piece.range), piece.request, 0))
        self.assertEqual(work["ticket_hour_left"], HOUR)
        self.assertEqual(door.lanes, [piece.range], "Core resolved the range from the miner's lease")
        # The full node signed nothing and reserved nothing for itself on the way.
        self.assertEqual({item.owner for item in door.self_reservations.store.live(NOW).values()}, {MINER})
        # It announces the piece to its neighbours like any live reservation.
        self.assertEqual([json.loads(item)["owner"] for item in door.kind.pieces()], [MINER])
        self.assertEqual(SelfReservation.from_wire(self.saved()["piece"]), piece)

    def test_the_hour_is_the_miners_and_never_moves(self):
        door = self.door()
        client = self.client(door)
        _, first = self.ticket(client)
        piece = self.held(door)
        # Twenty minutes later, a new head, the cycle's next round number: the same piece, the same E.
        self.at(1200, door)
        _, again = self.ticket(client, round_index=1)
        self.assertEqual(again["assigned_ticket"], first["assigned_ticket"])
        self.assertEqual(again["ticket_hour_left"], HOUR - 1200)
        self.assertEqual(len(self.signed), 1)
        # After a restart of the miner: read from its disk, same hour.
        restarted = self.client(door)
        _, after = self.ticket(restarted)
        self.assertEqual(after["assigned_ticket"], first["assigned_ticket"])
        self.assertEqual(len(self.signed), 1)
        self.assertEqual(self.held(door), piece)

    def test_another_full_node_serves_the_same_ticket(self):
        first, second = self.door("first"), self.door("second")
        _, work = self.ticket(self.client(first))
        piece = self.held(first)
        # The first node is gone. The second never heard of the piece, and it is now too old for a deposit
        # there (a door takes no piece issued more than SKEW seconds ago): the ticket is still served.
        self.at(900, second)
        moved = self.client(second)
        _, again = self.ticket(moved)
        self.assertEqual(again["assigned_ticket"], work["assigned_ticket"])
        self.assertEqual(again["ticket_hour_left"], HOUR - 900)
        self.assertEqual(second.requests, ["status", "deposit", "planned-work"])
        self.assertEqual(len(self.signed), 1, "no second reservation: the hour cannot be moved")
        self.assertIsNone(second.self_reservations.store.held(MINER, NOW + 900))
        # A node that received the piece from its neighbours simply confirms it.
        third = self.door("third")
        self.assertIs(third.self_reservations.store.receive(piece, NOW), True)
        _, same = self.ticket(self.client(third))
        self.assertEqual(same["assigned_ticket"], work["assigned_ticket"])

    def test_a_lost_file_gets_the_held_piece_back(self):
        door = self.door()
        _, work = self.ticket(self.client(door))
        (self.state().parent / LightReservations.NAME).unlink()
        self.at(600, door)
        _, again = self.ticket(self.client(door))
        self.assertEqual(again["assigned_ticket"], work["assigned_ticket"])
        self.assertEqual(again["ticket_hour_left"], HOUR - 600)
        self.assertEqual(len(self.signed), 1)
        self.assertEqual(SelfReservation.from_wire(self.saved()["piece"]), self.held(door))


class NextTicket(ClientCase):
    def test_after_its_report_the_miner_takes_the_next_range(self):
        class Lowest:
            def choice(self, pool):
                return min(pool)
        door = self.door()
        door.self_reservations.store.rng = Lowest()
        client = self.client(door)
        _, first = self.ticket(client)
        self.assertEqual(first["range"], "100")
        # The report is staged at the full node (its own table) and the client saw the receipt.
        door_base.DoorCase.report(door, MINER, 100)
        client._door_tickets.reported(first["request_id"])
        self.at(300, door)
        _, second = self.ticket(client, round_index=1)
        self.assertEqual(second["range"], "101")
        self.assertEqual(second["ticket_hour_left"], HOUR, "a new ticket, with its own hour")
        self.assertEqual(len(self.signed), 2)
        self.assertEqual(self.saved()["done"], ["100"])
        # Before its report nothing new is signed, even when the cycle asks early for the next round.
        _, early = self.ticket(client, round_index=2)
        self.assertEqual(early["assigned_ticket"], second["assigned_ticket"])
        self.assertEqual(len(self.signed), 2)

    def test_a_full_node_that_missed_the_report_cannot_reissue_the_range(self):
        door = self.door()
        client = self.client(door)
        _, first = self.ticket(client)
        client._door_tickets.reported(first["request_id"])  # staged at another node; this one has not got it
        with self.assertRaises(WorkServiceUnavailable):
            self.ticket(client, round_index=1)
        self.assertEqual(len(self.signed), 1, "the miner never signs twice for one live ticket")

    def test_a_range_closed_by_a_gold_ends_the_ticket(self):
        door = self.door(window=[100, 101])
        client = self.client(door)
        _, first = self.ticket(client)
        taken = int(first["range"])
        door.window = [str(number) for number in (100, 101) if number != taken]
        door.head = "c4" * 32
        _, second = self.ticket(client, round_index=1)
        self.assertNotEqual(second["range"], first["range"])
        self.assertEqual(self.saved()["done"], [first["range"]])

    def test_proven_work_is_named_to_the_door(self):
        door = self.door()
        door.light_door = LightDoor(0, clock=lambda: NOW)  # closed to owners without proven work
        client = self.client(door)
        with self.assertRaises(WorkServiceUnavailable):
            self.ticket(client)
        self.assertEqual(self.signed, [], "nothing is signed for a reservation that cannot be kept")
        # The miner's Gold on range 77 is in a recent block: it names the range, the node asks its own Core.
        tickets = client._door_tickets
        tickets.requests["ab" * 32] = "77"
        tickets.accepted_gold("ab" * 32)
        door.golds[77] = (MINER, 3)
        _, work = self.ticket(client)
        self.assertEqual(self.held(door).lease_wire(), work["assigned_ticket"])


class WhatTheMinerChecks(ClientCase):
    def lying(self, **changes):
        door = self.door()
        honest = door.self_reservation_offer

        def offer(payload):
            reply = honest(payload)
            reply["offer"] = {**reply["offer"], **changes}
            return reply
        door.self_reservation_offer = offer
        return door

    def test_a_false_request_or_plan_is_refused_before_signing(self):
        for changes in ({"request": "b2" * 32}, {"anchor": "d4" * 32}, {"range": "x"}, {"range": str(1 << 64)}):
            with self.subTest(changes=changes):
                self.signed.clear()
                client = self.client(self.lying(**changes))
                with self.assertRaises(WorkConnectionError) as refused:
                    self.ticket(client)
                # A miner that follows the plan waits out any refusal: it never stops, and never signs.
                self.assertRegex(str(refused.exception), "different request|another plan")
                self.assertEqual(self.signed, [])

    def test_a_range_already_computed_is_refused(self):
        door = self.door(window=[100])
        client = self.client(door)
        tickets = client._door_state(self.state().parent, MINER)
        tickets.spend(100)
        honest = door.self_reservations.offer
        door.self_reservations.offer = lambda payload: honest({**payload, "done": []})  # ignores what it is told
        with self.assertRaises(WorkConnectionError):
            self.ticket(client)
        self.assertEqual(self.signed, [])

    def test_a_ticket_other_than_the_signed_one_is_refused(self):
        door = self.door()
        honest = door.planned_work

        def other_ticket(payload, **options):
            reply = honest(payload, **options)
            lease = reply["work"]["assigned_ticket"]
            reply["work"]["assigned_ticket"] = lease[:40] + ("0" if lease[40] != "0" else "1") + lease[41:]
            return reply
        door.planned_work = other_ticket
        with self.assertRaises(WorkConnectionError):
            self.ticket(self.client(door))
        # The piece is kept all the same: its hour started when the miner signed it.
        self.assertEqual(SelfReservation.from_wire(self.saved()["piece"]), self.held(door))

    def test_a_foreign_held_piece_is_refused(self):
        door = self.door()
        stranger = "0014" + "22" * 20
        number = 150
        from self_reservations import reservation_challenge
        request = lane_request(CHAIN, ANCHOR, number)
        other = SelfReservation(CHAIN, stranger, number, request, NOW + HOUR, "0a" * 16,
                                sign(stranger, reservation_challenge(CHAIN, request, number, stranger, "0a" * 16,
                                                                     NOW + HOUR)))
        client = self.client(self.lying(held=other.wire(), range=str(number), request=request))
        with self.assertRaises(WorkConnectionError):
            self.ticket(client)
        self.assertEqual(self.signed, [])

    def test_a_clock_too_far_from_the_network_signs_nothing(self):
        door = self.door()
        for offset in (SKEW + 1, -SKEW - 1, 86400):
            with self.subTest(offset=offset):
                self.now = NOW + offset
                with self.assertRaises(WorkClockDiffers) as refused:
                    self.ticket(self.client(door))
                self.assertIn(f"{abs(offset)} seconds", str(refused.exception))
                self.assertIn("Set the date and time", str(refused.exception))
                self.assertEqual(self.signed, [])
        self.assertIsInstance(refused.exception, WorkServiceUnavailable, "the miner waits and says why")
        self.now = NOW + SKEW
        _, work = self.ticket(self.client(door))
        self.assertEqual(self.held(door).deadline, NOW + SKEW + HOUR)

    def test_a_refused_deposit_is_not_a_ticket(self):
        door = self.door()
        door.self_reservations.deposit = lambda payload: {"time": NOW, "range": "1", "deadline": 1, "kept": False,
                                                          "refusal": "full"}
        with self.assertRaises(WorkServiceUnavailable):
            self.ticket(self.client(door))
        self.assertFalse((self.state().parent / LightReservations.NAME).exists(),
                         "a piece no full node kept is not this miner's ticket")


class WhoUsesTheDoor(ClientCase):
    def test_a_node_that_is_not_a_door_is_not_asked(self):
        plain = self.door(serving=False)
        with self.assertRaises(WorkServiceUnavailable):
            self.ticket(self.client(plain))
        self.assertEqual(set(plain.requests), {"status"})
        self.assertEqual(self.signed, [])

    def test_a_full_nodes_own_miner_keeps_its_own_route(self):
        door = self.door()
        owned = self.client(door, owned_work=True)
        self.assertFalse(owned.door_dialogue)
        self.assertEqual(owned.other_door_clients(), [])

    def test_issuer_chains_never_use_the_door(self):
        old = "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"
        client = LightWorkClient("https://127.0.0.1:1", old, PIN)
        self.assertFalse(client.door_dialogue)

    def test_reports_and_gold_of_an_own_reservation_go_to_any_door(self):
        first, second = self.door("first"), self.door("second")
        client = self.client(first, second)
        _, work = self.ticket(client)
        report = mock.Mock(owner=MINER, assigned_ticket=work["assigned_ticket"])
        self.assertIsNone(client._assigned_work_gateway(HEAD, report), "no issuer to look for")
        others = client.other_door_clients()
        self.assertEqual([(other.host, other.port) for other in others],
                         [("127.0.0.1", int(second.origin.rsplit(":", 1)[1]))])
        self.assertEqual(others[0]._gateways, (others[0]._preferred,), "bound to that node alone")


class SavedFile(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def piece(self, owner=MINER, number=5):
        from self_reservations import reservation_challenge
        request = lane_request(CHAIN, ANCHOR, number)
        return SelfReservation(CHAIN, owner, number, request, NOW + HOUR, "0b" * 16,
                               sign(owner, reservation_challenge(CHAIN, request, number, owner, "0b" * 16, NOW + HOUR)))

    def test_kept_until_its_hour_for_its_plan_only(self):
        tickets = LightReservations(self.folder, CHAIN, MINER)
        piece = self.piece()
        tickets.keep(piece, ANCHOR)
        again = LightReservations(self.folder, CHAIN, MINER)
        self.assertEqual(again.current(ANCHOR, NOW + HOUR - 1), piece)
        self.assertIsNone(again.current(ANCHOR, NOW + HOUR), "at E the ticket is over")
        self.assertIsNone(again.current("d4" * 32, NOW), "another plan")
        again.reported(piece.request)
        self.assertIsNone(again.current(ANCHOR, NOW))
        self.assertEqual(LightReservations(self.folder, CHAIN, MINER).done, ["5"])

    def test_another_key_or_chain_or_a_damaged_file(self):
        LightReservations(self.folder, CHAIN, MINER).keep(self.piece(), ANCHOR)
        self.assertIsNone(LightReservations(self.folder, CHAIN, "0014" + "22" * 20).current(ANCHOR, NOW))
        self.assertIsNone(LightReservations(self.folder, "b2" * 32, MINER).current(ANCHOR, NOW))
        path = self.folder / LightReservations.NAME
        saved = json.loads(path.read_text(encoding="ascii"))
        for damaged in (b"{", b"[]", json.dumps({**saved, "done": [1]}).encode(),
                        json.dumps({**saved, "piece": {**saved["piece"], "owner": "0014" + "22" * 20}}).encode(),
                        json.dumps({**saved, "piece": {**saved["piece"], "range": "x"}}).encode()):
            path.write_bytes(damaged)
            with self.subTest(damaged=damaged[:30]), self.assertLogs(level="WARNING") if damaged != b"[]" else \
                    mock.patch("builtins.id"):
                self.assertIsNone(LightReservations(self.folder, CHAIN, MINER).current(ANCHOR, NOW))

    def test_done_ranges_are_bounded_and_gold_is_remembered(self):
        tickets = LightReservations(self.folder, CHAIN, MINER)
        for number in range(DOOR_DONE_RANGES + 10):
            tickets.spend(number)
        self.assertEqual(len(tickets.done), DOOR_DONE_RANGES)
        self.assertEqual(tickets.done[-1], str(DOOR_DONE_RANGES + 9))
        piece = self.piece(number=900)
        tickets.keep(piece, ANCHOR)
        tickets.accepted_gold(piece.request)
        tickets.accepted_gold("ff" * 32)  # not one of this miner's tickets
        self.assertEqual(LightReservations(self.folder, CHAIN, MINER).gold, "900")
        # In memory only when the miner has no state folder.
        volatile = LightReservations(None, CHAIN, MINER)
        volatile.keep(piece, ANCHOR)
        self.assertEqual(volatile.current(ANCHOR, NOW), piece)


if __name__ == "__main__":
    unittest.main()
