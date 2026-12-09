"""Return of the Light Miner on the issuer-free chain: the door of a full node.

1. The dialogue: offer (a free range, nothing kept), the miner signs, deposit; the piece is then
   announced by the neighbour relay and judged valid by another node. The door signs nothing.
2. A node without a LightDoor is not a door: both routes are refused, by the gateway and over HTTP.
3. Refusals: another plan, a closed range, a forged piece, the node's own identity, a moved head.
4. The quota of strangers, and proven work read from the node's own Core (a recent Gold of the owner).
5. A live ticket is handed back, not replaced: the hour cannot be moved by asking again.
6. HTTP: the two routes exist, are bounded, and are never offered to Work peers.
7. The public listener: its short route table, nobody is local, the node's own routes are absent.
"""
from contextlib import ExitStack, closing
from hashlib import sha256
import http.client
import json
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
from threading import Thread
import unittest
from unittest import mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
import open_ticket_assignments  # noqa: E402
import relay_self_reservations  # noqa: E402
import self_reservations  # noqa: E402
from gold_chain_rules import FRONTIER_RULES, SELF_RESERVATION_RULES, open_audit_seed, rules_for  # noqa: E402
from horizon_core_rpc import CoreRpcError  # noqa: E402
from light_gateway import CoreObservationError, HeadChanged, InvalidScope  # noqa: E402
from loopback_http import (LIGHT_DOOR_OPERATIONS, LIGHT_DOOR_PUBLIC_ROUTES, MAX_BODY_BYTES, POST_OPERATIONS,  # noqa: E402
                           ROUTES, LoopbackHttpHarness, json_too_deep)
from native_work_transport import WORK_ROUTES  # noqa: E402
from open_ticket_assignments import OpenTicketAssignments  # noqa: E402
from planned_work_gateway import PlannedWorkGateway  # noqa: E402
from relay_self_reservations import (DOOR_SCHEMA, MAX_DONE_RANGES, RESERVATION, LightDoor,  # noqa: E402
                                     add_self_reservation_kind)
from self_reservations import HOUR, SKEW, SelfReservation, lane_request, reservation_challenge  # noqa: E402

CHAIN = "a1" * 32
HEAD = "c3" * 32
ANCHOR = "d4" * 32
HEAD_AFTER, HEAD_CLOSED = "c4" * 32, "c5" * 32
NOW = 1_800_000_000
NODE = "0014" + "aa" * 20
MINER = "0014" + "11" * 20
OTHER = "0014" + "22" * 20
CLAIM_BLOCK = "e5" * 32


def fake_sign(actor, challenge):
    return "sig:" + sha256((actor + "|" + challenge).encode()).hexdigest()


def fake_verify(actor, signature, challenge):
    return signature == fake_sign(actor, challenge)


class Signer:
    def __init__(self, script):
        self.script, self.chain = script, CHAIN
        self.sign, self.verify = fake_sign, fake_verify


class Gateway(PlannedWorkGateway):
    """A PlannedWorkGateway reduced to what the door reads: the head, the window, Core's claim of a range."""

    def __init__(self, folder, name, owner=NODE, window=range(100, 500)):  # noqa: super().__init__ needs a Core
        self.genesis, self.ready, self.head = CHAIN, True, HEAD
        self.window = [str(value) for value in window]
        self.golds = {}  # range -> (owner, confirmations)
        self.core_calls = []
        signer = Signer(owner)
        self.database = os.path.join(folder, name + ".sqlite")
        self.ticket_assignments = OpenTicketAssignments(self.database, signer, epoch_issuer=signer,
                                                        clock=lambda: NOW)

    def _head(self):
        return {"ready": self.ready, "head_hash": self.head}

    def _ready_head(self, expected, operation):
        if expected is not None and expected != self.head:
            raise HeadChanged("Expected head is no longer current")
        if not self.ready:
            raise CoreObservationError("not ready")
        return {"genesis": CHAIN, "head_hash": self.head, "head_height": 900, "ready": True}

    def _call(self, method, params):
        self.core_calls.append(method)
        if method == "getpgngoldticketplan":
            return {"head_hash": self.head, "anchor": ANCHOR, "ticket_rule": "self_reservation", "self_window": 400,
                    "self_reservation_window": list(self.window)}
        if method == "getpgngoldauditdraw":
            number = params[0]
            if number not in self.golds:
                raise CoreRpcError(-25, "The range has no Gold claim on this branch")
            request, report = "f1" * 32, "f2" * 32
            beacon = "f3" * 32
            return {"claim_block": CLAIM_BLOCK, "request_id": request, "report_id": report,
                    "owner": self.golds[number][0], "bootstrap": True, "entries": 0, "ranked": [],
                    "beacon": beacon, "seed": open_audit_seed(CHAIN, beacon, request, report), "window": 2}
        if method == "getblockheader":
            return {"hash": params[0], "confirmations": next(iter(self.golds.values()))[1]}
        raise AssertionError(method)


class Relay:
    def __init__(self):
        self.kinds = {}

    def add_kind(self, handler):
        self.kinds[handler.name] = handler


def signed(owner, offer, *, issued=NOW, generation="01" * 16, signer=None):
    """What the Light Miner does with an offer: it recomputes the request id and signs its own piece."""
    number = int(offer["range"])
    request = lane_request(CHAIN, offer["anchor"], number)
    assert request == offer["request"]
    deadline = issued + HOUR
    challenge = reservation_challenge(CHAIN, request, number, owner, generation, deadline)
    return SelfReservation(CHAIN, owner, number, request, deadline, generation,
                           fake_sign(owner if signer is None else signer, challenge))


class DoorCase(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = folder.name
        stack = ExitStack()
        self.addCleanup(stack.close)
        free = lambda genesis: SELF_RESERVATION_RULES if genesis == CHAIN else rules_for(genesis)  # noqa: E731
        import open_audit_draw
        for module in (open_ticket_assignments, relay_self_reservations, self_reservations, open_audit_draw):
            stack.enter_context(mock.patch.object(module, "rules_for", free))

    def node(self, name, *, door=True, strangers=20, **options):
        gateway = Gateway(self.folder, name, **options)
        relay = Relay()
        service = add_self_reservation_kind(relay, gateway)
        if door:
            gateway.light_door = LightDoor(strangers, clock=lambda: NOW)
        return gateway, service, relay.kinds[RESERVATION]

    @staticmethod
    def offer(gateway, owner=MINER, done=(), **more):
        return gateway.self_reservation_offer({"owner": owner, "head_hash": HEAD, "done": list(done), **more})

    @staticmethod
    def deposit(gateway, piece, **more):
        return gateway.self_reservation({"head_hash": HEAD, "reservation": piece.wire(), **more})

    @staticmethod
    def report(gateway, owner, number):
        with closing(sqlite3.connect(gateway.database)) as db, db:
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_reports (genesis TEXT NOT NULL,
                request_id TEXT NOT NULL, plan_anchor TEXT NOT NULL, range_hex TEXT NOT NULL, round INTEGER NOT NULL,
                actor_script TEXT NOT NULL, count_root TEXT NOT NULL, scientific_root TEXT NOT NULL,
                parent TEXT NOT NULL, signature TEXT NOT NULL, PRIMARY KEY (genesis, request_id))""")
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                       (CHAIN, lane_request(CHAIN, ANCHOR, number), ANCHOR, f"{number:016x}", 0, owner,
                        "0" * 64, "0" * 64, HEAD, "s"))


class FrontierGateway(Gateway):
    """Core on a chain whose list follows the highest Gold: it answers for the ranges asked outside the list."""
    admitted = frozenset()

    def _call(self, method, params):
        if method == "getpgngoldticketplan" and len(params) == 6:
            self.core_calls.append("self_ranges")
            return {"head_hash": self.head,
                    "self_admitted": [value for value in params[5] if int(value) in self.admitted]}
        return super()._call(method, params)


class FrontierDoor(DoorCase):
    """Audit of 9 Dec 2026: a range that left the drawing list is not a range closed by a Gold."""

    def setUp(self):
        super().setUp()
        stack = ExitStack()
        self.addCleanup(stack.close)
        frontier = lambda genesis: FRONTIER_RULES if genesis == CHAIN else rules_for(genesis)  # noqa: E731
        import open_audit_draw
        for module in (open_ticket_assignments, relay_self_reservations, self_reservations, open_audit_draw):
            stack.enter_context(mock.patch.object(module, "rules_for", frontier))

    def door(self, name, **options):
        gateway = FrontierGateway(self.folder, name, **options)
        service = add_self_reservation_kind(Relay(), gateway)
        gateway.light_door = LightDoor(20, clock=lambda: NOW)
        return gateway, service

    def test_a_ticket_survives_a_higher_gold_of_another_miner(self):
        door, service = self.door("door")
        offer = self.offer(door)["offer"]
        piece = signed(MINER, offer)
        self.assertIs(self.deposit(door, piece)["reservation"]["kept"], True)
        self.assertNotIn("self_ranges", door.core_calls)
        # Another miner's Gold, 200 ranges above: the list moves up, the miner's range stays free below it.
        other, _ = self.door("other", window=range(301, 701))
        for gateway in (door, other):
            gateway.head, gateway.window = HEAD_AFTER, [str(value) for value in range(301, 701)]
            gateway.admitted = {piece.range}
        again = door.self_reservation_offer({"owner": MINER, "head_hash": HEAD_AFTER, "done": []})["offer"]
        self.assertEqual((again["range"], again["held"]["deadline"]), (str(piece.range), piece.deadline))
        # Another full node, which never held it, still keeps it: the miner goes on with its search.
        kept = other.self_reservation({"head_hash": HEAD_AFTER, "reservation": piece.wire()})["reservation"]
        self.assertIs(kept["kept"], True)
        # A Gold on that very range: now it is closed, and the miner gets a new offer in the list.
        for gateway in (door, other):
            gateway.head, gateway.admitted = HEAD_CLOSED, set()
        fresh = self.door("fresh", window=range(301, 701))[0]
        fresh.head = HEAD_CLOSED
        refused = fresh.self_reservation({"head_hash": HEAD_CLOSED, "reservation": piece.wire()})["reservation"]
        self.assertEqual((refused["kept"], refused["refusal"]), (False, "closed"))
        new = door.self_reservation_offer({"owner": MINER, "head_hash": HEAD_CLOSED, "done": []})["offer"]
        self.assertNotIn("held", new)
        self.assertIn(int(new["range"]), range(301, 701))


class Dialogue(DoorCase):
    def test_offer_sign_deposit_relay(self):
        door, service, kind = self.node("door")
        reply = self.offer(door)
        self.assertEqual(reply["schema"], DOOR_SCHEMA)
        self.assertEqual((reply["head_hash"], reply["ready"]), (HEAD, True))
        offer = reply["offer"]
        self.assertEqual(set(offer), {"anchor", "time", "skew", "range", "request"})
        self.assertEqual((offer["anchor"], offer["time"], offer["skew"]), (ANCHOR, NOW, SKEW))
        self.assertIn(int(offer["range"]), range(100, 200))
        self.assertEqual(kind.pieces(), [], "an offer keeps nothing")
        piece = signed(MINER, offer)
        kept = self.deposit(door, piece)["reservation"]
        self.assertEqual(kept, {"time": NOW, "range": offer["range"], "deadline": NOW + HOUR, "kept": True,
                                "ticket_hour_left": HOUR})
        # The door relays it as any live reservation, and a neighbour judges it valid and keeps it.
        pieces = kind.pieces()
        self.assertEqual(len(pieces), 1)
        self.assertEqual(json.loads(pieces[0])["owner"], MINER)
        _, _, neighbour = self.node("neighbour", door=False, owner=OTHER)
        self.assertIs(neighbour.verify(pieces[0]), True)
        neighbour.deliver(pieces[0])
        self.assertEqual(neighbour.pieces(), pieces)
        # The lease the miner then sends with /v1/planned-work is its own signed piece: the door signed nothing.
        self.assertEqual(service.store.held(MINER, NOW), piece)
        self.assertNotIn(NODE, {item.owner for item in service.store.live(NOW).values()})

    def test_the_door_draws_around_its_own_and_others_ranges(self):
        door, service, _ = self.node("door", window=[100, 101, 102])
        own = service.reserve(NOW)
        first = signed(OTHER, self.offer(door, OTHER)["offer"])
        self.assertTrue(self.deposit(door, first)["reservation"]["kept"])
        left = ({100, 101, 102} - {own.range, first.range}).pop()
        for _ in range(20):
            self.assertEqual(int(self.offer(door)["offer"]["range"]), left)
        # Ranges the miner already computed elsewhere are not offered again.
        with self.assertRaises(CoreObservationError):
            self.offer(door, done=[str(left)])

    def test_a_live_ticket_is_handed_back_not_replaced(self):
        door, _, _ = self.node("door")
        piece = signed(MINER, self.offer(door)["offer"])
        self.assertTrue(self.deposit(door, piece)["reservation"]["kept"])
        again = self.offer(door)["offer"]
        self.assertEqual(again["held"], piece.wire())
        self.assertEqual((again["range"], again["request"]), (str(piece.range), piece.request))
        # A second piece, on another range or the same one, is refused: the hour cannot be moved.
        other_range = next(n for n in range(100, 200) if n != piece.range)
        second = signed(MINER, {"anchor": ANCHOR, "range": str(other_range),
                                "request": lane_request(CHAIN, ANCHOR, other_range)}, generation="02" * 16)
        self.assertEqual(self.deposit(door, second)["reservation"]["refusal"], "held")
        moved = signed(MINER, again, issued=NOW + 60, generation="03" * 16)
        self.assertEqual(self.deposit(door, moved)["reservation"]["refusal"], "held")
        # The same piece again (a retry, a restart): still kept, same hour.
        self.assertEqual(self.deposit(door, piece)["reservation"]["ticket_hour_left"], HOUR)
        # Its report staged here: the next offer is a new range, and the new piece is kept.
        self.report(door, MINER, piece.range)
        fresh = self.offer(door)["offer"]
        self.assertNotIn("held", fresh)
        self.assertNotEqual(fresh["range"], str(piece.range))
        self.assertTrue(self.deposit(door, signed(MINER, fresh, generation="04" * 16))["reservation"]["kept"])


class Refusals(DoorCase):
    def test_a_node_without_a_door_serves_nobody(self):
        plain, service, kind = self.node("plain", door=False)
        with self.assertRaises(InvalidScope):
            self.offer(plain)
        offer = {"anchor": ANCHOR, "range": "150", "request": lane_request(CHAIN, ANCHOR, 150)}
        with self.assertRaises(InvalidScope):
            self.deposit(plain, signed(MINER, offer))
        self.assertEqual(kind.pieces(), [])
        # Its own reservation is untouched by all this.
        self.assertEqual(service.reserve(NOW).owner, NODE)

    def test_malformed_requests(self):
        door, _, _ = self.node("door")
        offer = self.offer(door)["offer"]
        good = signed(MINER, offer).wire()
        for payload in (None, [], {}, {"owner": MINER, "head_hash": HEAD},
                        {"owner": MINER, "head_hash": HEAD, "done": "1"},
                        {"owner": MINER, "head_hash": HEAD, "done": [1]},
                        {"owner": MINER, "head_hash": HEAD, "done": ["-1"]},
                        {"owner": MINER, "head_hash": HEAD, "done": ["1"] * (MAX_DONE_RANGES + 1)},
                        {"owner": "zz", "head_hash": HEAD, "done": []},
                        {"owner": MINER, "head_hash": "c3", "done": []},
                        {"owner": MINER, "head_hash": HEAD, "done": [], "more": 1},
                        {"owner": MINER, "head_hash": HEAD, "done": [], "proven_range": 7}):
            with self.subTest(offer=payload), self.assertRaises(InvalidScope):
                door.self_reservation_offer(payload)
        for wire in (None, "x", {}, {**good, "genesis": "b2" * 32}, {**good, "range": 5},
                     {key: value for key, value in good.items() if key != "signature"},
                     {**good, "extra": 1}, {**good, "request": "b2" * 32}, {**good, "deadline": "soon"}):
            with self.subTest(wire=wire), self.assertRaises(InvalidScope):
                door.self_reservation({"head_hash": HEAD, "reservation": wire})
        with self.assertRaises(InvalidScope):
            door.self_reservation({"head_hash": HEAD, "reservation": good, "more": 1})
        with self.assertRaises(HeadChanged):
            door.self_reservation({"head_hash": "99" * 32, "reservation": good})
        with self.assertRaises(HeadChanged):
            door.self_reservation_offer({"owner": MINER, "head_hash": "99" * 32, "done": []})

    def test_the_nodes_own_identity_is_not_served(self):
        # Its own miner asks /v1/planned-work with its signed authorization (audit I7), never the door.
        door, service, _ = self.node("door")
        with self.assertRaises(InvalidScope):
            self.offer(door, NODE)
        offer = {"anchor": ANCHOR, "range": "150", "request": lane_request(CHAIN, ANCHOR, 150)}
        with self.assertRaises(InvalidScope):
            self.deposit(door, signed(NODE, offer))
        self.assertEqual(service.store.live(NOW), {})

    def test_forged_backdated_closed(self):
        door, service, _ = self.node("door")
        offer = self.offer(door)["offer"]
        refusal = lambda piece: self.deposit(door, piece)["reservation"].get("refusal")  # noqa: E731
        self.assertEqual(refusal(signed(MINER, offer, signer=OTHER)), "forged")
        self.assertEqual(refusal(signed(MINER, offer, issued=NOW - SKEW - 1)), "backdated")
        self.assertEqual(refusal(signed(MINER, offer, issued=NOW + SKEW + 1)), "ahead")
        self.assertEqual(refusal(signed(MINER, offer, issued=NOW - HOUR)), "expired")
        outside = {"anchor": ANCHOR, "range": "99", "request": lane_request(CHAIN, ANCHOR, 99)}
        self.assertEqual(refusal(signed(MINER, outside)), "closed")
        self.assertEqual(service.store.live(NOW), {})
        door.ready = False
        service._window = (None, None, ())
        with self.assertRaises(CoreObservationError):
            self.offer(door)

    def test_a_deposit_cannot_take_a_held_range(self):
        door, service, _ = self.node("door")
        own = service.reserve(NOW)
        on_own = {"anchor": ANCHOR, "range": str(own.range), "request": own.request}
        early = signed(MINER, on_own, issued=NOW - 60)
        self.assertLess(early.rank(), own.rank())
        self.assertEqual(self.deposit(door, early)["reservation"]["refusal"], "taken")
        self.assertEqual(service.reserve(NOW), own, "the node keeps its own ticket and its hour")


class Quota(DoorCase):
    def stranger(self, index):
        return "0014" + f"{index:040x}"

    def fill(self, door, count):
        for index in range(count):
            owner = self.stranger(index + 1)
            self.assertTrue(self.deposit(door, signed(owner, self.offer(door, owner)["offer"]))["reservation"]["kept"])

    def test_strangers_get_the_quota_not_the_pool(self):
        door, service, _ = self.node("door", strangers=3)
        self.fill(door, 3)
        with self.assertRaises(CoreObservationError) as refused:
            self.offer(door)
        self.assertEqual(str(refused.exception), "light_door_full")
        # A piece signed without an offer is refused too, with its word.
        direct = {"anchor": ANCHOR, "range": "190", "request": lane_request(CHAIN, ANCHOR, 190)}
        self.assertEqual(self.deposit(door, signed(MINER, direct))["reservation"]["refusal"], "full")
        # The node's own miner is not concerned.
        self.assertEqual(service.reserve(NOW).owner, NODE)
        self.assertNotIn("getpgngoldauditdraw", door.core_calls, "Core is not asked without a named range")

    def test_proven_work_passes(self):
        door, service, _ = self.node("door", strangers=1)
        self.fill(door, 1)
        door.golds[77] = (MINER, 12)  # the miner's Gold, 12 blocks deep on this branch
        offer = self.offer(door, proven_range="77")["offer"]
        piece = signed(MINER, offer)
        self.assertEqual(self.deposit(door, piece)["reservation"]["refusal"], "full", "the range must be named")
        self.assertTrue(self.deposit(door, piece, proven_range="77")["reservation"]["kept"])
        self.assertEqual(service.store.strangers(NOW), 1)

    def test_what_is_not_proven_work(self):
        door, _, _ = self.node("door", strangers=0)
        check = lambda owner, number: door.light_door.proven(door, owner, number, HEAD)  # noqa: E731
        door.golds[77] = (MINER, 12)
        self.assertTrue(check(MINER, 77))
        self.assertFalse(check(OTHER, 77), "another owner's Gold")
        self.assertFalse(check(MINER, 78), "no Gold on that range")
        door.golds[77] = (MINER, 289)
        self.assertFalse(check(MINER, 77), "older than the blocks the chain draws its auditors from")
        door.golds[77] = (MINER, 288)
        self.assertTrue(check(MINER, 77))
        door.golds[77] = (MINER, -1)
        self.assertFalse(check(MINER, 77), "a claim off the best chain")
        door._call = mock.Mock(side_effect=CoreObservationError("busy"))
        self.assertFalse(check(MINER, 79), "Core busy: a stranger, never an error")
        # A closed door for strangers refuses the unproven owner outright.
        with self.assertRaises(CoreObservationError):
            door.self_reservation_offer({"owner": OTHER, "head_hash": HEAD, "done": [], "proven_range": "5"})

    def test_door_settings(self):
        for bad in (-1, 51, 2.0, "20", None, True):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                LightDoor(bad)
        self.assertEqual(LightDoor().strangers, 20)


def post(port, path, payload, *, host=None, raw=None):
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    try:
        body = json.dumps(payload).encode() if raw is None else raw
        connection.request("POST", path, body, {"Host": host or f"127.0.0.1:{port}", "Content-Type": "application/json"})
        response = connection.getresponse()
        return response.status, json.loads(response.read())
    finally:
        connection.close()


def get(port, path):
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    try:
        connection.request("GET", path, headers={"Host": f"127.0.0.1:{port}"})
        response = connection.getresponse()
        return response.status, json.loads(response.read())
    finally:
        connection.close()


class Http(DoorCase):
    def serve(self, gateway, *, public=False):
        server = LoopbackHttpHarness(gateway)
        if public:
            server.public_door, server.public_routes = True, LIGHT_DOOR_PUBLIC_ROUTES
        thread = Thread(target=server.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
        thread.start()
        self.addCleanup(thread.join, 5)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return server.server_port

    def test_the_two_routes_over_http(self):
        door, _, kind = self.node("door")
        port = self.serve(door)
        status, reply = post(port, "/v1/self-reservation-offer", {"owner": MINER, "head_hash": HEAD, "done": []})
        self.assertEqual((status, reply["schema"]), (200, DOOR_SCHEMA))
        piece = signed(MINER, reply["offer"])
        status, reply = post(port, "/v1/self-reservation", {"head_hash": HEAD, "reservation": piece.wire()})
        self.assertEqual((status, reply["reservation"]["kept"]), (200, True))
        self.assertEqual(len(kind.pieces()), 1)
        status, reply = post(port, "/v1/self-reservation", {"head_hash": "99" * 32, "reservation": piece.wire()})
        self.assertEqual((status, reply["error"]), (409, "head_changed"))
        status, reply = post(port, "/v1/self-reservation", {"head_hash": HEAD, "reservation": {}})
        self.assertEqual((status, reply["error"]), (400, "invalid_scope"))
        status, reply = post(port, "/v1/self-reservation", None, raw=b"x" * (MAX_BODY_BYTES + 1))
        self.assertEqual((status, reply["error"]), (413, "body_too_large"))
        self.assertEqual(get(port, "/v1/self-reservation")[0], 405)

    def test_a_plain_node_answers_as_if_the_routes_did_not_exist(self):
        plain, _, _ = self.node("plain", door=False)
        port = self.serve(plain)
        for path in LIGHT_DOOR_OPERATIONS:
            status, reply = post(port, path, {"owner": MINER, "head_hash": HEAD, "done": []})
            self.assertEqual((status, reply["error"]), (404, "capability_unavailable"), path)

    def test_never_offered_to_work_peers(self):
        # A Light Miner comes over HTTPS through a door's listener. A Core peer has its own relay kind.
        self.assertFalse(LIGHT_DOOR_OPERATIONS & WORK_ROUTES)
        self.assertLessEqual(LIGHT_DOOR_OPERATIONS, POST_OPERATIONS.keys())
        for path in LIGHT_DOOR_OPERATIONS:
            self.assertTrue(callable(getattr(PlannedWorkGateway, POST_OPERATIONS[path])))

    def test_the_public_listener(self):
        door, _, _ = self.node("door")
        door.reserve_owned_work = mock.Mock(return_value={"schema": "X"})
        door.work_peers = mock.Mock(return_value={"schema": "X"})
        door.social = mock.Mock(return_value={"schema": "X"})
        door.application_owned_work = True
        door.compact_audit_take = mock.Mock(return_value={"schema": "shared"})
        door.owned_compact_audit_take = mock.Mock(return_value={"schema": "owned"})
        public, private = self.serve(door, public=True), self.serve(door)
        # The node's own routes do not exist there, whatever the client address (always 127.0.0.1 behind a relay).
        for path in ("/v1/owned-work-reserve", "/v1/social", "/v1/early-audit-replica", "/v1/gold-plan-approval",
                     "/v1/audit-payment-votes", "/v1/late-audit-challenge", "/v1/submit-ticket"):
            self.assertEqual(post(public, path, {})[1]["error"], "unknown_route", path)
        self.assertEqual(get(public, "/v1/work-peers")[1]["error"], "unknown_route")
        door.reserve_owned_work.assert_not_called()
        door.social.assert_not_called()
        # Nobody is the local miner on it: the shared audit route answers, never the owned one.
        self.assertEqual(post(public, "/v1/compact-audit-take", {})[1], {"schema": "shared"})
        self.assertEqual(post(private, "/v1/compact-audit-take", {})[1], {"schema": "owned"})
        # The private listener is unchanged.
        self.assertEqual(post(private, "/v1/owned-work-reserve", {})[1], {"schema": "X"})
        self.assertEqual(get(private, "/v1/work-peers")[1], {"schema": "X"})
        # The door dialogue is served on both.
        status, reply = post(public, "/v1/self-reservation-offer", {"owner": MINER, "head_hash": HEAD, "done": []})
        self.assertEqual((status, reply["schema"]), (200, DOOR_SCHEMA))

    def test_the_public_table(self):
        self.assertLessEqual(LIGHT_DOOR_PUBLIC_ROUTES, ROUTES.keys())
        for path in ("/v1/status", "/v1/planned-work", "/v1/planned-report", "/v1/planned-gold-work",
                     "/v1/planned-gold-submit", "/v1/planned-gold-inclusion", "/v1/open-audit-work",
                     "/v1/open-audit-open", "/v1/open-audit-answer", "/v1/wallet-coin", "/v1/wallet-submit",
                     "/v1/wallet-activity", "/v1/wallet-fee", "/v1/work-view", "/v1/network-metrics"):
            self.assertIn(path, LIGHT_DOOR_PUBLIC_ROUTES)
        for path in ("/v1/owned-work-reserve", "/v1/work-peers", "/v1/early-audit-replica", "/v1/social",
                     "/v1/audit-payment-votes", "/v1/gold-plan-approval", "/v1/gold-plan-approval-scope"):
            self.assertNotIn(path, LIGHT_DOOR_PUBLIC_ROUTES)

    def test_json_depth_is_bounded_whatever_the_python(self):
        self.assertFalse(json_too_deep(b'{"a":[[[[1]]]],"b":"[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[["}'))
        self.assertFalse(json_too_deep(b"[" * 32 + b"]" * 32))
        self.assertTrue(json_too_deep(b"[" * 33 + b"]" * 33))
        self.assertTrue(json_too_deep(b'{"a":' * 33 + b"1" + b"}" * 33))
        self.assertFalse(json_too_deep(b"[" + b"[]," * 100 + b"[]]"), "wide is not deep")
        self.assertFalse(json_too_deep(b'["\\"[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[\\\\"]'))
        door, _, _ = self.node("door")
        port = self.serve(door)
        status, reply = post(port, "/v1/self-reservation", None, raw=b"[" * 2000 + b"]" * 2000)
        self.assertEqual((status, reply["error"]), (400, "invalid_json"))


class DoorListener(unittest.TestCase):
    def test_listener_is_public_and_local(self):
        from gold_gateway_server import GoldGatewayServer, LightDoorServer
        self.assertIs(LightDoorServer.public_door, True)
        self.assertIs(LightDoorServer.public_routes, LIGHT_DOOR_PUBLIC_ROUTES)
        self.assertFalse(hasattr(GoldGatewayServer, "public_door"))
        tls = mock.Mock()
        with self.assertRaises(ValueError):
            LightDoorServer(object(), tls, 0, public_authority="not a name")
        server = LightDoorServer(object(), tls, 0, public_authority="door.example.org:8443")
        try:
            self.assertEqual(server.server_address[0], "127.0.0.1")
            self.assertEqual(server.accepted_hosts, {f"127.0.0.1:{server.server_port}", "door.example.org:8443"})
            # Its own slots: a full door never takes a slot of the node's own listener.
            self.assertEqual(server.slots._initial_value, 16)
        finally:
            server.server_close()

    def test_the_option_is_off_by_default_and_checked(self):
        from gold_gateway_server import main
        base = ["--genesis", "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b", "--rpc-port", "1",
                "--cookie", "c", "--state-root", "s", "--tls-cert", "a", "--tls-key", "b", "--port", "1"]
        for extra in (["--light-door"], ["--light-door-port", "5"], ["--light-door-strangers", "3"],
                      ["--light-door-authority", "door.example.org:8443"]):
            with self.subTest(extra=extra), mock.patch("sys.stderr"), self.assertRaises(SystemExit):
                main(base + extra)  # an issuer chain has no door; door settings need --light-door


if __name__ == "__main__":
    unittest.main()
