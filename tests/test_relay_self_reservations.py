"""Plan 81, step 3: self reservations made by the gateway and carried by the neighbour relay.

1. Old geneses: nothing is registered, the gateway is unchanged.
2. A node reserves its own ticket in the window Core reports; the piece travels
   A -> B -> C through the reservation kind and every node keeps the same winner.
3. A received piece is checked as the chain checks a claim: genesis, request id
   under the plan anchor, chain window, the owner's own signature, node rules.
"""
from contextlib import ExitStack
from hashlib import sha256
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
import open_ticket_assignments
import relay_self_reservations
import self_reservations
from gold_chain_rules import FRONTIER_RULES, SELF_RESERVATION_RULES, rules_for
from light_gateway import CoreObservationError
from open_ticket_assignments import OpenTicketAssignments
from relay_self_reservations import RESERVATION, SEARCHED, add_self_reservation_kind
from self_reservations import HOUR, SelfReservation, lane_request, reservation_challenge
from work_relay import STALE, WorkRelay

CHAIN = "a1" * 32
HEAD = "c3" * 32
OLD = "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"
NOW = 1_800_000_000


def fake_sign(actor, challenge):
    return "sig:" + sha256((actor + "|" + challenge).encode()).hexdigest()


def fake_verify(actor, signature, challenge):
    return signature == fake_sign(actor, challenge)


class Signer:
    def __init__(self, script, chain=CHAIN):
        self.script, self.chain = script, chain
        self.sign, self.verify = fake_sign, fake_verify


class Gateway:
    def __init__(self, folder, name, owner, genesis=CHAIN, window=range(100, 500)):
        self.genesis, self.ready, self.calls = genesis, True, 0
        self.window = [str(value) for value in window]
        signer = Signer(owner, genesis)
        self.ticket_assignments = OpenTicketAssignments(os.path.join(folder, name + ".sqlite"), signer,
                                                        epoch_issuer=signer, clock=lambda: NOW)

    def _head(self):
        return {"ready": self.ready, "head_hash": HEAD}

    def _call(self, method, params):
        assert method == "getpgngoldticketplan" and params == [HEAD, None, False, True]
        self.calls += 1
        return {"head_hash": HEAD, "anchor": CHAIN, "ticket_rule": "self_reservation", "self_window": 400,
                "self_reservation_window": list(self.window)}


class FrontierGateway(Gateway):
    """Core on a chain whose window follows the highest Gold: the drawing list moves up with every higher
    Gold, and Core says which of the ranges asked outside it a claim is still valid on (self_ranges)."""

    def __init__(self, *args, **options):
        super().__init__(*args, **options)
        self.head, self.admitted, self.questions = HEAD, set(), []

    def _head(self):
        return {"ready": self.ready, "head_hash": self.head}

    def _call(self, method, params):
        assert method == "getpgngoldticketplan" and params[0] == self.head
        if params[1:] == [None, False, True]:
            self.calls += 1
            return {"head_hash": self.head, "anchor": CHAIN, "ticket_rule": "self_reservation", "self_window": 400,
                    "self_reach": 65536, "self_reservation_window": list(self.window)}
        assert params[1:5] == [None, False, False, None] and len(params) == 6
        self.questions.append(list(params[5]))
        return {"head_hash": self.head, "self_admitted": [value for value in params[5] if int(value) in self.admitted]}

    def gold(self, head, window, admitted):
        """A Gold block: a new head, the list Core gives there, the ranges outside it still claimable."""
        self.head, self.window, self.admitted = head, [str(value) for value in window], set(admitted)


class Relay:
    def __init__(self):
        self.kinds = {}

    def add_kind(self, handler):
        self.kinds[handler.name] = handler
        return handler


def piece_bytes(owner, number, deadline=NOW + HOUR, generation="01" * 16, *, request=None, genesis=CHAIN):
    request = lane_request(CHAIN, CHAIN, number) if request is None else request
    challenge = reservation_challenge(CHAIN, request, number, owner, generation, deadline)
    item = dict(SelfReservation(CHAIN, owner, number, request, deadline, generation,
                                fake_sign(owner, challenge)).wire(), genesis=genesis)
    return json.dumps(item, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii")


class RelaySelfReservationTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = folder.name
        stack = ExitStack()
        self.addCleanup(stack.close)
        self_rules = lambda genesis: SELF_RESERVATION_RULES if genesis == CHAIN else rules_for(genesis)
        for module in (open_ticket_assignments, relay_self_reservations, self_reservations):
            stack.enter_context(mock.patch.object(module, "rules_for", self_rules))

    def node(self, name, owner, **options):
        gateway = Gateway(self.folder, name, owner, **options)
        relay = Relay()
        service = add_self_reservation_kind(relay, gateway)
        return gateway, service, relay.kinds.get(RESERVATION)

    def test_old_genesis_registers_nothing(self):
        gateway = Gateway(self.folder, "old", "0014" + "11" * 20, genesis=OLD)
        relay = Relay()
        self.assertIsNone(add_self_reservation_kind(relay, gateway))
        self.assertEqual(relay.kinds, {})
        self.assertFalse(hasattr(gateway, "self_reservations"))

    def test_searched_ranges_reach_a_node_with_an_empty_store(self):
        """A ticket without Gold leaves no trace on the chain: a new node learns the searched ranges
        from its neighbour, and draws its own tickets beside them."""
        from contextlib import closing
        import sqlite3
        relays = [Relay(), Relay(), Relay()]
        gates = [Gateway(self.folder, name, "0014" + digit * 20) for name, digit in (("a", "11"), ("b", "22"), ("c", "33"))]
        a, b, c = (add_self_reservation_kind(relay, gate) for relay, gate in zip(relays, gates))
        a_kind, b_kind, c_kind = (relay.kinds[SEARCHED] for relay in relays)
        self.assertEqual(a_kind.pieces(), [])  # nothing searched yet: nothing to tell
        with closing(sqlite3.connect(a.store.path)) as db, db:  # the table of PlannedGoldSettlement
            db.execute("""CREATE TABLE compact_gold_reports (genesis TEXT NOT NULL, request_id TEXT NOT NULL,
                plan_anchor TEXT NOT NULL, range_hex TEXT NOT NULL, round INTEGER NOT NULL, actor_script TEXT NOT NULL,
                count_root TEXT NOT NULL, scientific_root TEXT NOT NULL, parent TEXT NOT NULL, signature TEXT NOT NULL)""")
            db.executemany("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                           [(CHAIN, "%064x" % number, CHAIN, "%x" % number, 0, "0014" + "11" * 20, "", "", HEAD, "")
                            for number in list(range(100, 250)) + [90]])  # 90: a range the chain closed since
        pieces = a_kind.pieces()
        self.assertEqual(len(pieces), 1)
        self.assertEqual(json.loads(pieces[0]), {"genesis": CHAIN, "ranges": [str(n) for n in range(100, 250)]})
        # The relay judges a local piece before it announces it, and refuses a STALE one for good:
        # a node's own piece is valid for that node, and the real relay stores and announces it.
        self.assertIs(a_kind.verify(pieces[0]), True)

        class Transport:
            def peers(self):
                return [5]

            def send(self, peer, xid, reply, payload):
                return True

            def poll(self, *args):
                return None

        for kind in (a_kind, b_kind):
            carried = WorkRelay(Transport(), lambda name, data, kind=kind: kind.verify(data) if name == SEARCHED else STALE)
            if kind is a_kind:
                self.assertIsNotNone(carried.publish(SEARCHED, pieces[0], flush=False), "the owner announces its piece")
            else:
                self.assertIsNotNone(carried.publish(SEARCHED, pieces[0], flush=False), "a piece that teaches is kept")
        self.assertIs(b_kind.verify(pieces[0]), True)
        b_kind.deliver(pieces[0])
        self.assertEqual(b_kind.pieces(), pieces)       # told further: A -> B -> C, as B's own piece
        self.assertIs(b_kind.verify(pieces[0]), True)
        self.assertIsNotNone(WorkRelay(Transport(), lambda name, data: b_kind.verify(data)).publish(
            SEARCHED, b_kind.pieces()[0], flush=False))
        older = json.dumps({"genesis": CHAIN, "ranges": ["100", "101"]}, sort_keys=True, separators=(",", ":")).encode()
        self.assertIs(b_kind.verify(older), STALE)      # nothing new: not asked again, nobody struck
        self.assertIs(c_kind.verify(b_kind.pieces()[0]), True)
        c_kind.deliver(b_kind.pieces()[0])
        for _ in range(200):
            self.assertGreaterEqual(c.store.draw(list(range(100, 500)), NOW), 250)
        # Malformed or foreign pieces are refused with a strike; an unsorted or repeated list is not canonical.
        for item in ({"genesis": OLD, "ranges": ["100"]}, {"genesis": CHAIN, "ranges": []},
                     {"genesis": CHAIN, "ranges": ["101", "100"]}, {"genesis": CHAIN, "ranges": ["100", "100"]},
                     {"genesis": CHAIN, "ranges": ["0100"]}, {"genesis": CHAIN, "ranges": [100]},
                     {"genesis": CHAIN, "ranges": [str(n) for n in range(100, 501)]},
                     {"genesis": CHAIN, "ranges": ["100"], "more": 1}):
            data = json.dumps(item, sort_keys=True, separators=(",", ":")).encode("ascii")
            self.assertIs(c_kind.verify(data), False, item)
        # Ranges outside the window teach nothing; a head that is not ready cannot be judged yet.
        outside = json.dumps({"genesis": CHAIN, "ranges": ["5", "9000"]}, sort_keys=True, separators=(",", ":")).encode()
        self.assertIs(c_kind.verify(outside), STALE)
        gates[2].ready = False
        self.assertIsNone(c_kind.verify(pieces[0]))
        self.assertEqual(c_kind.pieces(), [])

    def test_reserve_and_carry(self):
        a_gate, a, a_kind = self.node("a", "0014" + "11" * 20)
        _, _, b_kind = self.node("b", "0014" + "22" * 20)
        _, _, c_kind = self.node("c", "0014" + "33" * 20)
        own = a.reserve(NOW)
        self.assertIn(own.range, range(100, 200))
        self.assertEqual(own.request, lane_request(CHAIN, CHAIN, own.range))
        self.assertEqual(a.reserve(NOW + 600), own)
        self.assertEqual(a_gate.calls, 1)  # the window is read once per head
        pieces = a_kind.pieces()
        self.assertEqual(len(pieces), 1)
        self.assertIs(a_kind.verify(pieces[0]), True)  # the owner's relay publishes its own winner
        for kind in (b_kind, c_kind):
            self.assertIs(kind.verify(pieces[0]), True)
            kind.deliver(pieces[0])
            self.assertIs(kind.verify(pieces[0]), True)  # held winner: announced again by this node too
            with self.assertRaises(ValueError):
                kind.deliver(pieces[0])  # but never kept twice
        self.assertEqual(b_kind.pieces(), pieces)
        self.assertEqual(c_kind.pieces(), pieces)
        # B draws around A's live range.
        _, b, _ = self.node("b2", "0014" + "22" * 20, window=[own.range, own.range + 1])
        b.store.receive(SelfReservation.from_wire(dict(json.loads(pieces[0]), genesis=CHAIN)), NOW)
        self.assertEqual(b.reserve(NOW).range, own.range + 1)

    def test_a_range_that_left_the_list_is_not_a_closed_range(self):
        """Audit of 9 Dec 2026: on a chain whose list follows the highest Gold, another miner's higher Gold
        moves the list above a ticket that is still valid. The ticket was dropped mid-search."""
        frontier = lambda genesis: FRONTIER_RULES if genesis == CHAIN else rules_for(genesis)  # noqa: E731
        with ExitStack() as stack:
            for module in (open_ticket_assignments, relay_self_reservations, self_reservations):
                stack.enter_context(mock.patch.object(module, "rules_for", frontier))
            gates = [FrontierGateway(self.folder, name, "0014" + digit * 20, window=range(900, 1300))
                     for name, digit in (("fa", "11"), ("fb", "22"))]
            (a, a_kind), (b, b_kind) = [(add_self_reservation_kind(relay, gate), relay.kinds[RESERVATION])
                                        for gate, relay in ((gate, Relay()) for gate in gates)]
            own = a.reserve(NOW)
            self.assertIn(own.range, range(900, 1000))
            piece = a_kind.pieces()[0]
            self.assertEqual(gates[0].questions, [])  # every known range is in the list: Core is not asked
            # A Gold on range 1300 by someone else: the list now starts at 1101, range own.range stays free.
            for gate in gates:
                gate.gold("d4" * 32, range(1101, 1501), {own.range})
            self.assertEqual(a.reserve(NOW + 600), own, "the miner keeps its ticket and its hour")
            self.assertEqual(a.reserve(NOW + 700), own)
            self.assertEqual(gates[0].questions, [[str(own.range)]])  # asked once per head
            self.assertIs(a_kind.verify(piece), True)  # still announced
            self.assertIs(b_kind.verify(piece), True)  # and still kept by a neighbour that never saw it
            b_kind.deliver(piece)
            self.assertEqual(b.store.live(NOW)[own.range], own)
            self.assertEqual(b.reserve(NOW).range // 100, 11)  # a new ticket is drawn in the list (1101..1200)
            # A forged piece outside the list is refused before Core is asked anything.
            forged = dict(json.loads(piece_bytes("0014" + "88" * 20, 950)), signature="sig:" + "0" * 64)
            asked = len(gates[1].questions)
            self.assertIs(b_kind.verify(json.dumps(forged, sort_keys=True, separators=(",", ":")).encode()), False)
            self.assertEqual(len(gates[1].questions), asked)
            # Then a Gold closes that very range: now the ticket is spent, everywhere.
            for gate in gates:
                gate.gold("e5" * 32, range(1101, 1501), set())
            self.assertIs(b_kind.verify(piece), STALE)
            after = a.reserve(NOW + 800)
            self.assertNotEqual(after.range, own.range)
            self.assertIn(after.range, range(1101, 1501))
            # Core that cannot answer for this head: nothing is judged, nothing is dropped.
            gates[1].gold("f6" * 32, range(1101, 1501), set())
            gates[1]._call = mock.Mock(side_effect=[
                {"head_hash": "f6" * 32, "anchor": CHAIN, "ticket_rule": "self_reservation",
                 "self_reservation_window": [str(value) for value in range(1101, 1501)]},
                {"head_hash": "00" * 32, "self_admitted": []}])
            self.assertIsNone(b_kind.verify(piece_bytes("0014" + "77" * 20, 950)))

    def test_too_many_kept_reservations_never_stop_the_node(self):
        """Audit of 9 Dec 2026: past the answers kept per head the question was an error, on every path. Real
        reservations kept alive on enough free ranges outside the list closed the door and took the miner's
        own ticket away."""
        frontier = lambda genesis: FRONTIER_RULES if genesis == CHAIN else rules_for(genesis)  # noqa: E731
        with ExitStack() as stack:
            for module in (open_ticket_assignments, relay_self_reservations, self_reservations):
                stack.enter_context(mock.patch.object(module, "rules_for", frontier))
            stack.enter_context(mock.patch.object(relay_self_reservations, "MAX_ADMITTED_ANSWERS", 3))
            gate = FrontierGateway(self.folder, "fc", "0014" + "11" * 20, window=range(900, 1300))
            relay = Relay()
            service, kind = add_self_reservation_kind(relay, gate), relay.kinds[RESERVATION]
            own = service.reserve(NOW)
            others = {number: "0014" + f"{number - 900:02x}" * 20 for number in range(1000, 1008)}
            for number, owner in others.items():
                kind.deliver(piece_bytes(owner, number))
            self.assertEqual(len(service.store.live(NOW)), 9)
            # Someone's higher Gold moves the list above all nine; every one of them stays claimable.
            gate.gold("d4" * 32, range(1301, 1701), {own.range, *others})
            self.assertEqual(service.reserve(NOW + 60), own, "the miner keeps its ticket and its hour")
            self.assertEqual(gate.questions[0], [str(own.range)])   # its own range alone: no neighbour holds it back
            service.open_ranges(service.window())
            self.assertEqual(gate.questions[1], ["1000", "1001"])   # then the others while the answers fit
            # A neighbour's piece is still judged on its own range, past the answers kept.
            self.assertIs(kind.verify(piece_bytes(others[1007], 1007)), True)
            self.assertIs(kind.verify(piece_bytes(others[1006], 1006)), True)
            self.assertLessEqual(len(service._admitted[1]), 3)
            self.assertEqual(service.reserve(NOW + 120), own)
            self.assertEqual(service.open_ranges(service.window()) - set(range(1301, 1701)), {own.range, 1000, 1001})

    def test_checked_as_the_chain_checks_it(self):
        gateway, _, kind = self.node("judge", "0014" + "44" * 20)
        owner = "0014" + "55" * 20
        self.assertIs(kind.verify(piece_bytes(owner, 150)), True)
        self.assertIs(kind.verify(piece_bytes(owner, 150, genesis="a2" * 32)), False)
        self.assertIs(kind.verify(piece_bytes(owner, 150, request="b2" * 32)), False)
        self.assertEqual(kind.verify(piece_bytes(owner, 99)), STALE)    # outside the chain window
        self.assertEqual(kind.verify(piece_bytes(owner, 150, deadline=NOW)), STALE)
        forged = json.loads(piece_bytes(owner, 150))
        forged["signature"] = "sig:" + "0" * 64
        self.assertIs(kind.verify(json.dumps(forged, sort_keys=True, separators=(",", ":")).encode()), False)
        self.assertIs(kind.verify(piece_bytes(owner, 150).replace(b",", b", ", 1)), False)  # not canonical
        self.assertIs(kind.verify(b"{}"), False)
        kind.deliver(piece_bytes(owner, 150))
        self.assertIs(kind.verify(piece_bytes(owner, 150, NOW + HOUR + 60, "02" * 16)), False)  # hour moved
        with self.assertRaises(ValueError):
            kind.deliver(piece_bytes(owner, 151, generation="03" * 16))  # one range per owner
        gateway.ready = False
        kind.service._window = (None, None, ())
        self.assertIsNone(kind.verify(piece_bytes("0014" + "66" * 20, 160)))
        gateway.ready = True
        gateway._call = mock.Mock(side_effect=CoreObservationError("busy"))
        kind.service._window = (None, None, ())
        self.assertIsNone(kind.verify(piece_bytes("0014" + "66" * 20, 160)))

    def test_ticket_is_resolved_by_core(self):
        gateway, service, _ = self.node("miner", "0014" + "77" * 20)
        window_call = gateway._call
        seen = []

        def core(method, params):
            if method == "getpgngoldticketplan":
                return window_call(method, params)
            seen.append(params)
            return dict(verified_head=HEAD, anchor=CHAIN, request_id=params_piece[0].request,
                        range=str(params_piece[0].range), start="1", end="2")
        params_piece = []
        original = service.reserve

        def reserve(now=None):
            piece = original(NOW)
            params_piece[:] = [piece]
            return piece
        service.reserve = reserve
        with mock.patch.object(SelfReservation, "lease_wire", lambda piece: "aa"):
            gateway._call = core
            piece, lease, lane = service.ticket()
        self.assertEqual(lease, "aa")
        self.assertEqual(seen, [dict(anchor=CHAIN, plan_witness="", actor="0014" + "77" * 20, round=0,
                                     expected_head=HEAD, assigned_ticket="aa", engine_contract=True)])
        self.assertEqual(lane["range"], str(piece.range))
        gateway._call = lambda method, params: (window_call(method, params) if method == "getpgngoldticketplan"
                                                else dict(verified_head=HEAD, anchor=CHAIN, request_id="ee" * 32,
                                                          range=str(piece.range)))
        with mock.patch.object(SelfReservation, "lease_wire", lambda piece: "aa"):
            with self.assertRaises(CoreObservationError):
                service.ticket()


if __name__ == "__main__":
    unittest.main()
