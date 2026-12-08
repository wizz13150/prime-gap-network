"""Self reservations of an issuer-free chain, made here and carried by the neighbour relay.

Plan 81, step 3 (ETAPE3-SANS-EMETTEUR.md, section 2). Only on a genesis whose
rules say self reservation; on every other genesis nothing is registered.

SelfReservationService.reserve is the gateway entry point: the node's own Work
identity signs its own ticket (OpenTicketAssignments.accept_self) in the window
Core reports at the ready head (getpgngoldticketplan, self_reservation_window).

The "reservation" kind carries each live reservation this node holds (its own and
the winners it received). A received piece is checked as the chain checks a claim:
  - canonical piece of this genesis, well formed (SelfReservation);
  - request id = Core's RequestIdentity(range) under the plan anchor at the head;
  - range inside the chain window at the head (else STALE: closed, or our view lags);
  - the owner's own signature on the ticket assignment message, then the node
    rules of SelfReservations.judge (hour not moved, one range per owner, no
    backdating, same winner everywhere).
Verdicts: True valid; False malformed, foreign or forged (strike); STALE expired,
known, outside the window (no strike); None head not ready or Core busy.
"""

import threading

from gold_chain_rules import rules_for
from light_gateway import CoreObservationError
from relay_gold import decode_piece, encode_piece
from self_reservations import SelfReservation, lane_request
from work_relay import STALE

RESERVATION = "reservation"
_FIELDS = frozenset({"genesis", "owner", "range", "request", "deadline", "generation", "signature"})


class SelfReservationService:
    def __init__(self, gateway):
        self.gateway = gateway
        self._window = (None, None, ())  # head, plan anchor, ranges
        self._lock = threading.Lock()

    @property
    def store(self):
        assignments = self.gateway.ticket_assignments
        return None if assignments is None else assignments.self_store(self.gateway.genesis)

    def window(self):
        """(head, plan anchor, ranges) at the ready head, read once per head; None when not ready."""
        head = self.gateway._head()
        if not head["ready"]:
            return None
        with self._lock:
            if self._window[0] == head["head_hash"]:
                return self._window
        state = self.gateway._call("getpgngoldticketplan", [head["head_hash"], None, False, True])
        ranges = state.get("self_reservation_window") if type(state) is dict else None
        if (type(state) is not dict or state.get("head_hash") != head["head_hash"]
                or state.get("ticket_rule") != "self_reservation" or type(ranges) is not list
                or any(type(value) is not str or not value.isdigit() or len(value) > 20 for value in ranges)):
            raise CoreObservationError("The self-reservation window is unavailable")
        current = head["head_hash"], state["anchor"], tuple(int(value) for value in ranges)
        with self._lock:
            self._window = current
        return current

    def reserve(self, now=None):
        """This node's own live reservation (the same piece and hour until E)."""
        observed = self.window()
        if observed is None:
            raise CoreObservationError("The local head is not ready")
        _, anchor, ranges = observed
        genesis = self.gateway.genesis
        return self.gateway.ticket_assignments.accept_self(
            genesis, list(ranges), lambda number: lane_request(genesis, anchor, number), now)


    def ticket(self, now=None):
        """This node's reservation resolved by Core as a Work range (pgnpreviewticketlane), at the head the
        window was read on: what the miner computes, and the lease its Gold claim carries."""
        piece = self.reserve(now)
        head, anchor, _ = self.window()
        lease = piece.lease_wire()
        lane = self.gateway._call("pgnpreviewticketlane", dict(
            anchor=anchor, plan_witness="", actor=piece.owner, round=0, expected_head=head,
            assigned_ticket=lease, engine_contract=True))
        if (type(lane) is not dict or lane.get("verified_head") != head or lane.get("anchor") != anchor
                or lane.get("request_id") != piece.request or lane.get("range") != str(piece.range)):
            raise CoreObservationError("Core did not resolve the self reservation")
        return piece, lease, lane


class ReservationKind:
    name = RESERVATION

    def __init__(self, service):
        self.service = service

    @property
    def genesis(self):
        return self.service.gateway.genesis

    def encode(self, piece):
        return encode_piece({**piece.wire(), "genesis": piece.genesis})

    def _piece(self, data):
        item = decode_piece(data, self.genesis, _FIELDS)
        return SelfReservation.from_wire({**item, "genesis": self.genesis})

    def verify(self, data):
        try:
            piece = self._piece(data)
        except (ValueError, TypeError):
            return False
        store = self.service.store
        if store is None:
            return STALE
        try:
            observed = self.service.window()
        except CoreObservationError:
            return None
        if observed is None:
            return None
        _, anchor, ranges = observed
        if piece.request != lane_request(self.genesis, anchor, piece.range):
            return False
        if piece.range not in ranges:
            return STALE
        if store.live().get(piece.range) == piece:
            # The winner this node holds (its own or one it kept): valid, and what it announces.
            # The relay never asks twice for a piece it stores, so this is the local publish path.
            return True
        return store.judge(piece, open_ranges=set(ranges))

    def deliver(self, data):
        piece = self._piece(data)
        store = self.service.store
        observed = self.service.window() if store is not None else None
        open_ranges = set(observed[2]) if observed is not None else None
        if store is None or store.receive(piece, open_ranges=open_ranges) is not True:
            raise ValueError("The reservation was not kept")

    def pieces(self):
        store = self.service.store
        if store is None:
            return []
        return [self.encode(piece) for piece in store.live().values()]


def add_self_reservation_kind(relay, gateway):
    """Register the reservation kind on an issuer-free chain with a local Work identity; returns the
    service (also kept as gateway.self_reservations) or None on every other chain."""
    assignments = getattr(gateway, "ticket_assignments", None)
    if (not rules_for(gateway.genesis).self_reservation or assignments is None
            or assignments.self_store(gateway.genesis) is None):
        return None
    service = SelfReservationService(gateway)
    gateway.self_reservations = service
    if relay is not None:
        relay.add_kind(ReservationKind(service))
    return service
