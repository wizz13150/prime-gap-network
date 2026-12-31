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

The door (9 Dec 2026, return of the Light Miner). A Light Miner has no Core and no
neighbour: it signs its own reservation, with the same key and message as a node, and
deposits it at a full node that serves Light Miners. That node never signs for it:
  offer    draws a free range for the owner and names its request id (nothing is kept);
  deposit  checks the signed piece exactly as a neighbour's, with the door's stricter
           rules (SelfReservations.serve), keeps it, and the relay announces it.
A node is a door only when its gateway carries a LightDoor (gateway.light_door, on
every full node of the application). LightDoor holds the limits that keep audit B2 from becoming possible without
even a node: a quota of live reservations for owners without proven work, proven work
(a Gold of the owner in the recent blocks of this branch, read from Core) outside it.
"""

from collections import OrderedDict
import sqlite3
import threading
from time import monotonic, time

from gold_chain_rules import rules_for
from horizon_core_rpc import CoreRpcError
from light_gateway import SCRIPT, CoreObservationError, HeadChanged, IdentityPlaceHeld, InvalidScope, _hash
from relay_gold import decode_piece, encode_piece
from self_reservations import (AHEAD_WORKERS, CARD_PLACES, HELD, POOL, SKEW, WORKERS, LeaseEnd, PlaceHeld, PoolShort,
                               SelfReservation, four_cards, lane_request,
                               workers_active)
from work_relay import STALE

RESERVATION = "reservation"
RESERVATION_END = "reservation-end"
SEARCHED = "searched"
_FIELDS = frozenset({"genesis", "owner", "range", "request", "deadline", "generation", "signature"})
DOOR_SCHEMA = "PGN_LIGHT_SELF_RESERVATION_V1"
# Of the 100 ranges of the draw, one door keeps at most this many for owners without proven work.
DOOR_STRANGERS = 20
# Ranges a Light Miner may name as already computed (it changed door, or this door restarted).
MAX_DONE_RANGES = 64
MAX_ADMITTED_QUERY = 1024  # ranges per getpgngoldticketplan question (Core refuses more)
MAX_ADMITTED_ANSWERS = 4096  # answers kept per head; past it only the ranges a call names are still asked


def _range_text(value):
    return type(value) is str and value.isdigit() and len(value) <= 20 and int(value) < 1 << 64


class LightDoor:
    """The limits of a full node that serves Light Miners. A gateway without one is not a door."""

    def __init__(self, strangers=DOOR_STRANGERS, *, clock=time):
        self.strangers, self.clock = strangers, clock

    def proven(self, gateway, owner, range_number, head):
        """True when owner mined the Gold claimed on range_number, in the recent blocks the chain draws
        its auditors from, on this node's branch. Read from this node's own Core; the miner only names
        the range. Anything unreadable is "not proven": the owner then counts as a stranger."""
        from open_audit_draw import OpenAuditDrawError, draw_for
        draw = draw_for(gateway)
        if draw is None:
            return False
        try:
            claim = draw.read(range_number, head)
            if claim is None or claim["owner"] != owner:
                return False
            header = gateway._call("getblockheader", [claim["claim_block"]])
        except (CoreRpcError, CoreObservationError, OpenAuditDrawError, OSError, RuntimeError, ValueError):
            return False
        depth = header.get("confirmations") if type(header) is dict else None
        return type(depth) is int and 1 <= depth <= draw.rules.draw.work_blocks


class SelfReservationService:
    def __init__(self, gateway):
        self.gateway = gateway
        self._expiry_ranges = ()  # cached with _window, never used to expand a draw
        self._ledger_lock, self._ledger_reader = threading.Lock(), None
        self._settled = (None, frozenset())
        self._window = (None, None, ())  # head, plan anchor, ranges
        self.hear_first = None           # waits for the neighbours' reservations at the opening (NeighbourRelay.hear_first)
        self.announce = None             # publishes a new reservation at once (NeighbourRelay.publish_soon)
        self._tops = OrderedDict()       # head -> highest range a Gold closed (Core self_top), None when not stated
        self._admitted = (None, {})      # head, {range outside the list: Core admits a claim on it}
        self._beyond = (None, {})        # head, {first range: (Core admits some, ranges to draw past the list)}
        self._lock = threading.Lock()

    @property
    def store(self):
        assignments = self.gateway.ticket_assignments
        return None if assignments is None else assignments.self_store(self.gateway.genesis)

    def window(self, *, display_only=False, deferred=None):
        """(head, plan anchor, ranges) at the ready head, read once per head; None when not ready."""
        head = self.gateway._head()
        if not head["ready"]:
            return None
        with self._lock:
            current, expiry_ranges = self._window, self._expiry_ranges
        if current[0] != head["head_hash"]:
            current, expiry_ranges = self._read_window(head)
            with self._lock:
                self._window, self._expiry_ranges = current, expiry_ranges
        # The chain view is cacheable by tip. Signed hours can expire at this very same tip.
        if not display_only and expiry_ranges:
            unknown = self._reconcile(head, current[1], expiry_ranges)
            if deferred is not None and unknown:
                deferred.update(unknown)
        return current

    def _reconcile(self, head, anchor, ranges):
        settlement = getattr(self.gateway, "gold_settlement", None)
        if settlement is not None:
            store = self.store
            if store is not None and store.rules.report_audits_from:
                try:
                    return settlement.release_expired_self_reports(store, head, anchor, ranges)
                except sqlite3.Error as error:
                    raise CoreObservationError("Self reservation history unavailable") from error

    def placed_ranges(self, tip):
        """The ranges whose report a block of this tip's branch holds, read from the blocks themselves: a
        neighbour's ticket on one of them is spent here too, whether or not its report reached this node."""
        rounds = getattr(getattr(self.gateway, "open_audits", None), "autonomous", None)
        return frozenset() if rounds is None else rounds.placed_ranges(tip)

    def admission_ranges(self, observed, number):
        """Reconcile a received ticket or report without adding a range to the draw.

        For an unlisted candidate open_ranges checks both Core admission and the
        complete qualified ledger. Recheck that same tip before using its height.
        Display callers use open_ranges directly and never retire a report.
        """
        if observed is None:
            raise CoreObservationError("The local head is not ready")
        tip, anchor, listed = observed
        opened = self.open_ranges(observed, number)
        if number not in listed and number in opened and rules_for(self.gateway.genesis).report_audits_from:
            self._reconcile(self._check_tip(tip), anchor, (number,))
        return opened

    def ledger_ready(self, observed, number):
        """Whether open_ranges can judge this range at once: the settled ledger of this tip is read, or no range
        needs it. Else it is being read on a thread of its own, whose first caller waits RELAY_WAIT at most: its
        pages grow with the chain, and the relay's network thread never waits for them."""
        tip, _, listed = observed
        if (not rules_for(self.gateway.genesis).report_audits_from or self._settled[0] == tip
                or (self.store.live_ranges() | {number}) <= set(listed)):
            return True
        reader = self._ledger_reader
        if reader is None or not reader.is_alive():
            def read():
                try:
                    self._qualified(tip)
                except (CoreObservationError, HeadChanged):
                    pass  # asked again at the piece's next look
            reader = self._ledger_reader = threading.Thread(target=read, name="settled-ledger", daemon=True)
            reader.start()
            reader.join(RELAY_WAIT)
        return self._settled[0] == tip

    def _qualified(self, tip):
        """Physical ranges settled at one exact tip. A request can have several owners.
        Core 1.0.23 exposes the qualified ledger in the gold-only tickets view, including
        non-Gold reports. Only cache a complete read. Never use relay hints as evidence.
        """
        settled = self._settled
        if settled[0] == tip:
            return settled[1]  # never behind a read of another tip
        with self._ledger_lock:
            if self._settled[0] == tip:
                return self._settled[1]
            covered = set()
            offset, total = 0, None
            size = 100  # getpgnworkview RPC page limit
            while total is None or offset < total:
                view = self.gateway._call("getpgnworkview", ["tickets", offset, size])
                state = view.get("state") if isinstance(view, dict) else None
                if (not isinstance(state, dict) or view.get("schema") != "PGN_WORK_VIEW_V1"
                        or view.get("kind") != "tickets" or view.get("offset") != offset
                        or view.get("limit") != size or state.get("genesis") != self.gateway.genesis
                        or state.get("lease_offset") != offset):
                    raise CoreObservationError("Invalid settled ticket page")
                if state.get("bestblockhash") != tip:
                    raise HeadChanged("Core moved while reading settled tickets")
                count, rows = state.get("active_lease_count"), state.get("leases")
                if (type(count) is not int or count < 0 or total is not None and count != total
                        or type(rows) is not list or len(rows) != min(size, count - offset)):
                    raise CoreObservationError("Incomplete settled ticket page")
                for row in rows:
                    number = row.get("ticket_number") if isinstance(row, dict) else None
                    if (not _range_text(number) or not number.isascii() or number.startswith("0")
                            or row.get("state") != "audits_passed"):
                        raise CoreObservationError("Invalid settled ticket range")
                    covered.add(rules_for(self.gateway.genesis).ticket_range(int(number)))  # shown number to range
                offset += len(rows)  # a duplicate range is still a row on the next page boundary
                total = count
            self._settled = tip, frozenset(covered)
            return self._settled[1]

    def _further(self, tip, first):
        """The ranges a claim is valid on at this tip among the MAX_ADMITTED_QUERY from first on, past the
        drawing list. Core applies its validation rule; a range the ledger settled is left out."""
        with self._lock:
            if self._beyond[0] != tip:
                self._beyond = (tip, {})
            kept = self._beyond[1].get(first)
        if kept is None:
            page = [str(number) for number in range(first, min(first + MAX_ADMITTED_QUERY, 1 << 64))]
            admitted = self._admit(tip, page) if page else set()
            settled = self._qualified(tip) if admitted and rules_for(self.gateway.genesis).report_audits_from else ()
            kept = bool(admitted), tuple(int(number) for number in page
                                         if number in admitted and int(number) not in settled)
            with self._lock:
                if self._beyond[0] == tip:
                    self._beyond[1][first] = kept
        return kept

    def _from_full_pool(self, observed, choose, *, observed_places=None, deferred=None):
        """choose(ranges, minimum) draws a new ticket. It raises PoolShort while fewer than minimum ranges are
        available, and the list is then read further up, as far as the chain admits a claim (self_reach).

        Alex: 100 tickets are always available. Core lists self_window (400) free ranges and does not know the
        live reservations, so past 300 live tickets that list alone holds fewer. The draw itself judges the
        count: nothing can shrink the pool between the two. Only a chain read to the end of its reach lets a
        ticket be drawn among fewer. A Core that cannot answer makes the new ticket wait, never a live one."""
        tip, anchor, ranges = observed
        rules, deferred = rules_for(self.gateway.genesis), set() if deferred is None else deferred
        numbers = self._draw_window(observed, observed_places=observed_places, deferred=deferred)
        if self.store is None or not rules.self_reach or not ranges:
            return choose(numbers, 0)
        with self._lock:
            if tip not in self._tops:  # its bound is gone: read the list and its bound again, together
                self._window = (None, None, ())
                raise HeadChanged("The self-reservation window moved")
            top = self._tops[tip]
        first = ranges[-1] + 1
        # Core GoldRangeInReach: the reach ends self_reach above the highest Gold. The list can end far below it.
        stop = min(max(ranges[-1], -1 if top is None else top) + rules.self_reach + 1, 1 << 64)
        while True:
            try:
                return choose(numbers, POOL if first < stop else 0)
            except PoolShort:
                # A page without one admitted range is not the end: Golds may close all of it.
                page = self._further(tip, first)[1]
                first += MAX_ADMITTED_QUERY
            if not page:
                continue
            # A report whose hour ended up there returns to the draw as it does on the list.
            deferred |= self._reconcile(self._check_tip(tip), anchor, page) or set()
            places = None if observed_places is None else {}
            numbers += self._draw_window((tip, anchor, page), observed_places=places, deferred=deferred)
            if places:
                observed_places.update(places)

    def _admit(self, tip, page):
        state = self.gateway._call("getpgngoldticketplan", [tip, None, False, False, None, page])
        admitted = state.get("self_admitted") if type(state) is dict else None
        if (type(state) is not dict or state.get("head_hash") != tip or type(admitted) is not list
                or any(type(value) is not str for value in admitted) or not set(admitted) <= set(page)):
            raise CoreObservationError("The self-reservation window is unavailable")
        return set(admitted)

    def _legacy_window(self, tip, ranges, rules):
        """The old frontier already omits Golds. Replace qualified entries only
        when the window was full. Ask Core itself about any additional candidates.
        """
        settled = self._qualified(tip)
        free = [n for n in ranges if n not in settled]
        if len(ranges) == rules.self_window and len(free) < len(ranges):
            # The normal frontier ends above the highest Gold. Even when all
            # 400 entries were searched, do not stop at an empty first page.
            start = ranges[-1] + 1
            stop = min(start + rules.self_reach, 1 << 64)
            for first in range(start, stop, MAX_ADMITTED_QUERY):
                page = [str(n) for n in range(first, min(first + MAX_ADMITTED_QUERY, stop))
                        if n not in settled]
                if not page:
                    continue
                admitted = self._admit(tip, page)
                free.extend(int(n) for n in page if n in admitted)
                if len(free) >= rules.self_window or not admitted:
                    break
        return tuple(free[:rules.self_window])

    def _read_window(self, head):
        state = self.gateway._call("getpgngoldticketplan", [head["head_hash"], None, False, True])
        ranges = state.get("self_reservation_window") if type(state) is dict else None
        if (type(state) is not dict or state.get("head_hash") != head["head_hash"]
                or state.get("ticket_rule") != "self_reservation" or type(ranges) is not list
                or any(type(value) is not str or not value.isdigit() or len(value) > 20 for value in ranges)):
            raise CoreObservationError("The self-reservation window is unavailable")
        tip, top = head["head_hash"], state.get("self_top")
        with self._lock:
            # One entry per head: a slow answer about an older head never replaces the one in use.
            self._tops[tip] = int(top) if _range_text(top) else None
            while len(self._tops) > 8:
                self._tops.popitem(last=False)
        numbers = tuple(map(int, ranges))
        certified = state.get("self_draw_from") == "lowest_unsearched"
        expiry_ranges = numbers if certified else ()
        rules = rules_for(self.gateway.genesis)
        if rules.report_audits_from and not certified:
            numbers = self._legacy_window(tip, numbers, rules)
            # The legacy list alone cannot attest absence. On a matching frontier
            # plan, intersect M14's ledger-filtered ranges with Core's explicit
            # claim admission at the same tip. M11 still checks both audit keys,
            # the signed hour and all placement evidence before archiving.
            if (numbers and rules.self_reach and state.get("self_window") == rules.self_window
                    and state.get("self_reach") == rules.self_reach):
                admitted = self._admit(tip, [str(n) for n in numbers])
                expiry_ranges = tuple(n for n in numbers if str(n) in admitted)
        return (tip, state["anchor"], numbers), expiry_ranges

    def open_ranges(self, observed, *candidates, others=True):
        """The ranges a Gold claim is still valid on at this head: the drawing list, and on a chain whose
        window follows the highest Gold (gold_chain_rules, self_reach) the ranges below or above that
        list that Core still admits, among the live reservations kept here and the candidates.

        On such a chain the list starts half a window below the highest Gold and moves up with every
        higher Gold, so a free range leaves it while its ticket is still valid: reading "not in the
        list" as "closed by a Gold" made a node drop its own ticket mid-search and refuse its
        neighbours'. Core answers with the rule block validation uses (getpgngoldticketplan,
        self_ranges). On the other chains the list is the rule, and no question is asked.

        The candidates (the range a call is about, this node's own ticket) are always judged. The other
        reservations kept here are judged while the answers of this head fit MAX_ADMITTED_ANSWERS; past
        it they read as not open at this head, which costs their owners a refresh and nobody a penalty.
        Too many of them never stops the node (audit of 9 Dec 2026: an error here closed the door and
        took the miner's own ticket away for as long as someone kept 4097 real reservations alive).
        others=False asks about the candidates alone: a live ticket is given back to its owner without
        depending on any neighbour's reservation (review of 16 Dec 2026)."""
        head, _, ranges = observed
        listed = set(ranges)
        if not rules_for(self.gateway.genesis).self_reach:
            return listed
        store = self.store
        asked = {int(number) for number in candidates} - listed
        kept = set() if store is None or not others else store.live_ranges() - listed - asked
        with self._lock:
            if self._admitted[0] != head:
                self._admitted = (head, {})
            known = dict(self._admitted[1])
        missing = sorted(asked - known.keys())
        room = max(0, MAX_ADMITTED_ANSWERS - len(known) - len(missing))
        missing += sorted(kept - known.keys())[:room]
        for first in range(0, len(missing), MAX_ADMITTED_QUERY):
            page = [str(number) for number in missing[first:first + MAX_ADMITTED_QUERY]]
            admitted = self._admit(head, page)
            # Even Core 1.0.24 tests only Gold closure and reach in self_admitted.
            # Do not let an old lease, a door or the relay undo the drawing filter.
            settled = self._qualified(head) if admitted and rules_for(self.gateway.genesis).report_audits_from else ()
            known.update({int(number): number in admitted and int(number) not in settled for number in page})
        if missing:
            with self._lock:
                if self._admitted[0] == head:
                    cache = self._admitted[1]
                    for number in missing:
                        if len(cache) >= MAX_ADMITTED_ANSWERS:
                            break
                        cache[number] = known[number]
        return listed | {number for number in asked | kept if known.get(number)}

    # ------------------------------------------------------------------ the door (served Light Miners)
    def _door(self, head_hash, *, deferred=None):
        door = getattr(self.gateway, "light_door", None)
        store = self.store
        if door is None or store is None:
            raise InvalidScope("This node does not serve Light Miners")
        observed = self.window(deferred=deferred)
        if observed is None:
            raise CoreObservationError("The local head is not ready")
        if observed[0] != head_hash:
            raise HeadChanged("The self-reservation window moved")
        return door, store, observed

    def _served_owner(self, owner):
        signer = self.gateway.ticket_assignments.self_signer(self.gateway.genesis)
        if type(owner) is not str or SCRIPT.fullmatch(owner) is None:
            raise InvalidScope("Expected a canonical owner script")
        if signer is not None and owner == signer.script:
            raise InvalidScope("This node's own miner reserves through its own Work route")

    @staticmethod
    def _proven_range(payload):
        """The optional "proven_range" of a door request: a range the owner says holds its recent Gold."""
        if "proven_range" not in payload:
            return None
        if not _range_text(payload["proven_range"]):
            raise InvalidScope("Expected a range number as proven work")
        return int(payload["proven_range"])

    def _draw_window(self, observed, *, observed_places=None, deferred=()):
        """Filter only a new draw. Keep the unfiltered plan for signed tickets and admission."""
        tip, anchor, ranges = observed
        genesis = self.gateway.genesis
        batches = getattr(getattr(self.gateway, "gold_settlement", None), "batches", None)
        if not ranges or batches is None or not rules_for(genesis).report_audits_from:
            return list(ranges)
        # A relayed place carries no lane number. Resolve its request under this exact anchor.
        requests = {lane_request(genesis, anchor, n): n for n in ranges}
        excluded = batches.placed_for_draw(requests, self._check_tip(tip), observed_places=observed_places)
        self._check_tip(tip)
        # A failed observation is neither an exclusion for the whole head nor
        # permission to reissue an archived report. Only this draw must wait.
        blocked = {requests[key] for key in excluded}
        blocked.update(requests[key] for key in deferred if key in requests)
        return [n for n in ranges if n not in blocked]

    def offer(self, payload):
        """POST /v1/self-reservation-offer: a free range for this owner to sign. Nothing is kept or signed."""
        if (type(payload) is not dict or not {"owner", "head_hash", "done"} <= payload.keys()
                or payload.keys() - {"owner", "head_hash", "done", "proven_range", "worker"}
                or not _hash(payload["head_hash"])
                or ("worker" in payload and (type(payload["worker"]) is not int
                                             or not 0 <= payload["worker"] < WORKERS))
                or type(payload["done"]) is not list or len(payload["done"]) > MAX_DONE_RANGES
                or not all(_range_text(value) for value in payload["done"])):
            raise InvalidScope("Expected an owner, an exact head and the ranges it already computed")
        owner, proven_range = payload["owner"], self._proven_range(payload)
        worker = payload.get("worker", 0)  # voie B: the card asking; absent from older Light Miners (worker 0)
        if worker and not workers_active(self.gateway.genesis, int(time())):
            raise InvalidScope("Tickets per card are not active on this chain yet")
        self._served_owner(owner)
        if self.hear_first is not None:
            self.hear_first()
        deferred = set()
        door, store, (head, anchor, ranges) = self._door(payload["head_hash"], deferred=deferred)
        now = int(door.clock())
        offer = {"anchor": anchor, "time": now, "skew": SKEW}
        # The owner's live ticket is always judged: its hour cannot move, however many reservations are kept here.
        own = store.own_range(owner, now, worker=worker)
        held = None if own is None else store.held(
            owner, now, open_ranges=self.open_ranges((head, anchor, ranges), own, others=False), worker=worker)
        if four_cards(self.gateway.genesis, now):
            # Whose ticket is on this place, under both its numbers: only the miner knows those of its own computer.
            offer["place"] = [piece.wire() for piece in self._on_place(store, (head, anchor, ranges), owner, worker, now)]
        if held is not None:
            if store.rules.report_audits_from:
                self._check_tip(head)
            # The hour of a live ticket cannot be moved: the owner goes on with the piece it signed.
            return {**offer, "range": str(held.range), "request": held.request, "held": held.wire()}
        if worker % AHEAD_WORKERS >= CARD_PLACES and four_cards(self.gateway.genesis, now):
            raise CoreObservationError("identity_card_limit")  # a card numbered above by an older miner
        open_ranges = self.open_ranges((head, anchor, ranges))
        if (store.strangers(now, open_ranges=open_ranges, asking=(owner, worker)) >= door.strangers
                and (proven_range is None or not door.proven(self.gateway, owner, proven_range, head))):
            raise CoreObservationError("light_door_full")
        wanted = dict(owner=owner, worker=worker, exclude={int(value) for value in payload["done"]},
                      offer_request=lambda n: lane_request(self.gateway.genesis, anchor, n))
        number = self._from_full_pool((head, anchor, ranges), lambda numbers, minimum: store.draw(
            numbers, now, minimum=minimum, **wanted), deferred=deferred)
        if number is None:
            raise CoreObservationError("issuer_work_window_unavailable")
        if store.rules.report_audits_from:
            self._check_tip(head)
        return {**offer, "range": str(number), "request": lane_request(self.gateway.genesis, anchor, number)}

    def _on_place(self, store, observed, owner, worker, now):
        """The live tickets of the place of this number (store.on_place), those in a block of this branch apart."""
        found = store.on_place(owner, worker, now, placed=self.placed_ranges(observed[0]))
        if found:
            opened = self.open_ranges(observed, *(piece.range for piece in found), others=False)
            found = [piece for piece in found if piece.range in opened]
        return found

    def end(self, payload):
        """POST /v1/self-reservation-end: keep the end of a lease its owner signed once its report is staged
        (self_reservations.LeaseEnd) and announce it at once. Returns kept True, or kept False with a refusal.

        Bound to no head (Astra): a block between the report and this call is exactly the case it is for. Kept only
        when this node holds the report of that very lease: a signed end alone does not prove the report."""
        if type(payload) is not dict or not {"end"} <= payload.keys() <= {"end", "head_hash"}:
            raise InvalidScope("Expected a signed lease end")
        try:
            end = LeaseEnd.from_wire(payload["end"], self.gateway.genesis)
        except (TypeError, ValueError) as error:
            raise InvalidScope("Malformed lease end") from error
        store = self.store
        if store is None:
            raise InvalidScope("This node keeps no self reservation")
        if store.staged_report(end.lease) != end.report:
            return {"kept": False, "refusal": "no-report"}
        return self._keep_end(store, end)

    def _keep_end(self, store, end):
        verdict = store.end(end)
        if verdict is True:
            self._announce()
            return {"kept": True}
        return {"kept": False, "refusal": "unknown" if verdict is None else str(verdict)}

    def own_report_staged(self, request, range_number, owner, proof):
        """This node's own miner staged the report of its own lease here (the local route): the node signs the end
        of that lease itself, in the background (a signature may wait), so its neighbours free its next ticket
        without waiting for the report's block (Astra, Q1). Never raises: the block frees it all the same."""
        store, assignments = self.store, self.gateway.ticket_assignments
        signer = None if assignments is None else assignments.self_signer(self.gateway.genesis)
        if store is None or signer is None or signer.script != owner or not proof:
            return None

        try:
            lease = SelfReservation.from_lease(self.gateway.genesis, request, range_number, owner, proof)
        except ValueError:
            return None
        with self._lock:
            ending = self.__dict__.setdefault("_ending", set())
            if lease.digest() in ending or len(ending) >= 16:
                return None  # one end per lease at a time (Astra: a report staged again starts no second thread)
            ending.add(lease.digest())

        def run():
            try:
                report = store.staged_report(lease)
                if report is None:
                    return
                challenge = LeaseEnd(lease, report, "x").challenge()
                self._keep_end(store, LeaseEnd(lease, report, signer.sign(owner, challenge)))
            except Exception as error:  # the end is a shortcut; the report's block frees the worker as before
                import logging
                logging.getLogger(__name__).info("The end of this node's own lease was not kept: %s", error)
            finally:
                with self._lock:
                    ending.discard(lease.digest())
        worker = threading.Thread(target=run, name="pgn-lease-end", daemon=True)
        try:
            worker.start()
        except RuntimeError:
            with self._lock:
                ending.discard(lease.digest())
            return None
        return worker

    def deposit(self, payload):
        """POST /v1/self-reservation: keep the reservation a Light Miner signed. Returns kept True, or
        kept False with the refusal (self_reservations: forged, expired, backdated, ahead, taken, held, full)."""
        if (type(payload) is not dict or not {"head_hash", "reservation"} <= payload.keys()
                or payload.keys() - {"head_hash", "reservation", "proven_range"} or not _hash(payload["head_hash"])):
            raise InvalidScope("Expected a signed reservation at an exact head")
        wire = payload["reservation"]
        try:
            if type(wire) is not dict or wire.get("genesis") != self.gateway.genesis:
                raise ValueError("A reservation of another chain")
            piece = SelfReservation.from_wire(wire)
        except (TypeError, ValueError) as error:
            raise InvalidScope("Malformed self reservation") from error
        proven_range = self._proven_range(payload)
        self._served_owner(piece.owner)
        door, store, (head, anchor, ranges) = self._door(payload["head_hash"])
        if piece.request != lane_request(self.gateway.genesis, anchor, piece.range):
            raise InvalidScope("The reservation names another plan or range")
        now = int(door.clock())
        result = {"time": now, "range": str(piece.range), "deadline": piece.deadline}
        open_ranges = self.admission_ranges((head, anchor, ranges), piece.range)
        if piece.range not in open_ranges:
            # Closed by a Gold, or our view lags: the miner asks for a new offer.
            return {**result, "kept": False, "refusal": "closed"}
        check = (lambda: self._check_tip(head)) if store.rules.report_audits_from else None
        known = store.is_live(piece, now)
        # A miner that shows its Gold never holds a place of the newcomers: cards always hold a ticket now, so a place
        # taken before that Gold would never come back (Fable audit, 23 Dec 2026).
        proven = proven_range is not None and door.proven(self.gateway, piece.owner, proven_range, head)
        verdict = store.serve(piece, now, open_ranges=open_ranges, strangers=door.strangers, proven=proven,
                              before_write=check)
        if verdict is True:
            if not known:
                self._announce()
            if store.rules.report_audits_from:
                self._check_tip(head)
            return {**result, "kept": True, "ticket_hour_left": max(0, piece.deadline - now)}
        holder = store.live(now).get(piece.range) if store.lost(piece, now) else None
        if holder is not None:
            # The earlier reservation itself (e0b89e7f): "taken" alone says the range is occupied, not who came
            # first. The Light Miner checks the order itself and stops only if it lost (bench 19 Dec 2026).
            result["holder"] = holder.wire()
        return {**result, "kept": False, "refusal": verdict}

    def reserve(self, now=None, *, worker=0):
        """This node's own live reservation for one worker (the same piece and hour until E)."""
        if self.hear_first is not None:
            self.hear_first()
        deferred = set()
        observed = self.window(deferred=deferred)
        if observed is None:
            raise CoreObservationError("The local head is not ready")
        genesis = self.gateway.genesis
        assignments, store = self.gateway.ticket_assignments, self.store
        signer = assignments.self_signer(genesis)
        own = None if store is None or signer is None else store.own_range(signer.script, now, worker=worker)
        observed_places = {}
        asked = () if own is None else (own,)
        at = 0 if store is None or signer is None else store._now(now)
        if four_cards(genesis, at):
            if worker % AHEAD_WORKERS >= CARD_PLACES:
                raise CoreObservationError("identity_card_limit")
            # Judged like its own ticket: those of the identity's other computers on this place.
            asked = tuple(piece.range for piece in store.on_place(signer.script, worker, at))
        open_ranges = self.open_ranges(observed, *asked, others=False)
        try:
            piece = self._reserve_from_pool(observed, open_ranges, now, worker, observed_places, deferred)
        except PlaceHeld as held:
            raise IdentityPlaceHeld(held.mine) from None
        if rules_for(genesis).report_audits_from:
            self._check_tip(observed[0])
        if piece is not None and piece.range != own:
            self._announce()
        return piece

    def _reserve_from_pool(self, observed, open_ranges, now, worker, observed_places, deferred):
        _, anchor, _ = observed
        genesis, assignments = self.gateway.genesis, self.gateway.ticket_assignments
        return self._from_full_pool(observed, lambda numbers, minimum: assignments.accept_self(
            genesis, numbers, lambda number: lane_request(genesis, anchor, number), now,
            # A range read past the list was admitted by Core at this same tip.
            open_ranges=open_ranges | set(numbers), observed_places=observed_places, minimum=minimum, worker=worker,
            before_write=(lambda: self._check_tip(observed[0])) if rules_for(genesis).report_audits_from else None),
            observed_places=observed_places, deferred=deferred)

    def _announce(self):
        """Tell the neighbours now instead of at the next sweep: until they know, they can draw the same range."""
        if self.announce is not None:
            self.announce()

    def ticket_lost(self, payload):
        """True when an earlier reservation of another miner holds the range of this node's own ticket."""
        if type(payload) is not dict or payload.keys() != {"reservation"}:
            raise InvalidScope("Expected this node's reservation")
        wire = payload["reservation"]
        try:
            if type(wire) is not dict or wire.get("genesis") != self.gateway.genesis:
                raise ValueError("A reservation of another chain")
            piece = SelfReservation.from_wire(wire)
        except (TypeError, ValueError) as error:
            raise InvalidScope("Malformed self reservation") from error
        return self.store is not None and self.store.lost(piece)

    def _check_tip(self, tip):
        current = self.gateway._head()
        if not current["ready"] or current["head_hash"] != tip:
            raise HeadChanged("The self-reservation window moved before delivery")
        return current

    def require_current(self, head, piece, now=None):
        """Do not dispatch a new calculation on a reservation lost during Core's preview."""
        if self.store.held(piece.owner, now, worker=piece.worker) != piece:
            raise HeadChanged("Self reservation changed during lane resolution")
        self._check_tip(head)

    def replay_settled(self, head, number):
        """A saved proof is not a new draw. The replay ends when the ledger settled its range, or when Core no
        longer admits a claim on it (most often a Gold, this ticket's own, already closed the range in a block):
        Core then refuses every replay, and retrying until hour E would keep the miner without a new ticket."""
        settled = number in self._qualified(head) or str(number) not in self._admit(head, [str(number)])
        self._check_tip(head)
        return settled

    def ticket(self, now=None, *, worker=0):
        """This node's reservation resolved by Core as a Work range (pgnpreviewticketlane), at the head the
        window was read on: what the miner computes, and the lease its Gold claim carries."""
        piece = self.reserve(now, worker=worker) if worker else self.reserve(now)  # worker 0: the call as before
        observed = self.window()
        if observed is None or piece.range not in self.open_ranges(observed, piece.range):
            raise HeadChanged("Self reservation closed before lane resolution")
        head, anchor, _ = observed
        lease = piece.lease_wire()
        lane = self.gateway._call("pgnpreviewticketlane", dict(
            anchor=anchor, plan_witness="", actor=piece.owner, round=0, expected_head=head,
            assigned_ticket=lease, engine_contract=True))
        if (type(lane) is not dict or lane.get("verified_head") != head or lane.get("anchor") != anchor
                or lane.get("request_id") != piece.request or lane.get("range") != str(piece.range)):
            raise CoreObservationError("Core did not resolve the self reservation")
        self.require_current(head, piece, now)
        return piece, lease, lane


RELAY_WAIT = 0.5  # seconds the relay's network thread may wait for a busy database or for the settled ledger's pages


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

    def wake_keys(self, data):
        """Waits for its owner's other pieces (an earlier lease, its report, its end); brings its owner and lease."""
        piece = self._piece(data)
        return {("owner", piece.owner)}, {("owner", piece.owner), ("lease", piece.owner, piece.range)}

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
            # Outside the list: Core is asked only for a piece its owner really signed, so a neighbour
            # cannot make this node question Core with forged range numbers.
            authentic = store.authentic(piece)
            if authentic is not True:
                return authentic
        if not self.service.ledger_ready(observed, piece.range):
            return None  # judged again in a moment
        try:
            open_ranges = self.service.admission_ranges(observed, piece.range)
        except CoreObservationError:
            return None
        if piece.range not in open_ranges:
            return STALE
        if store.is_live(piece):
            # The winner this node holds (its own or one it kept): valid, and what it announces.
            # The relay never asks twice for a piece it stores, so this is the local publish path.
            return True
        verdict = store.judge(piece, open_ranges=open_ranges, placed=self.service.placed_ranges(observed[0]))
        if (verdict is False and store.own_range(piece.owner, worker=piece.worker) not in (None, piece.range)
                and store.authentic(piece) is True):
            # A miner that lost its range moves on within seconds (light_ticket_cycle.TicketTaken). Its new
            # piece can get here before the one that beat it: judged again in a moment, not refused for good.
            return None
        return verdict

    def deliver(self, data):
        piece = self._piece(data)
        store = self.service.store
        observed = self.service.window() if store is not None else None
        if observed is not None and not self.service.ledger_ready(observed, piece.range):
            raise ValueError("The settled ledger of this tip is being read")  # offered again by the relay
        open_ranges = self.service.admission_ranges(observed, piece.range) if observed is not None else None
        if (open_ranges is None or piece.range not in open_ranges
                or store.receive(piece, open_ranges=open_ranges,
                                 placed=self.service.placed_ranges(observed[0]), wait=RELAY_WAIT) is not True):
            raise ValueError("The reservation was not kept")

    def pieces(self):
        store = self.service.store
        if store is None:
            return []
        return [self.encode(piece) for piece in store.live().values()]


class ReservationEndKind:
    """The end of a lease, signed by its owner once its report is staged (self_reservations.LeaseEnd): it frees the
    owner's worker at every node that holds that very lease, before the report's block. Urgent, like the owner's
    next reservation that waits for it. An older node does not know this kind: it ignores it."""

    name = RESERVATION_END

    def __init__(self, service):
        self.service = service

    @property
    def genesis(self):
        return self.service.gateway.genesis

    def encode(self, end):
        return encode_piece({**end.wire(), "genesis": self.genesis})

    def _end(self, data):
        item = decode_piece(data, self.genesis, frozenset({"genesis", "lease", "report", "signature"}))
        return LeaseEnd.from_wire(item, self.genesis)

    def wake_keys(self, data):
        """Waits for the lease it ends; brings its owner (that owner's next lease may wait for it)."""
        lease = self._end(data).lease
        return {("lease", lease.owner, lease.range)}, {("owner", lease.owner)}

    def verify(self, data):
        try:
            end = self._end(data)
        except (ValueError, TypeError):
            return False
        store = self.service.store
        return STALE if store is None else store.judge_end(end)

    def deliver(self, data):
        store = self.service.store
        if store is None or store.end(self._end(data), wait=RELAY_WAIT) is not True:
            raise ValueError("The lease end was not kept")

    def pieces(self):
        store = self.service.store
        return [] if store is None else [self.encode(end) for end in store.ended()]


class SearchedKind:
    """Free ranges already searched without a Gold, told from neighbour to neighbour.

    One piece per node: the ranges of the chain window it holds a staged report for (its own tickets
    and the reports it received) or was told about. A node that starts with an empty store learns them
    from its first neighbour instead of computing them again (SelfReservations.hinted says why).
    Nothing is signed and nothing needs to be: a piece only names ranges of the window, a node keeps at
    most one window of them, and its draw falls back on them when nothing else is free. A neighbour that
    lies can only make a node search other free ranges first."""

    name = SEARCHED

    def __init__(self, service):
        self.service = service
        self._own = None  # the piece this node publishes now

    @property
    def genesis(self):
        return self.service.gateway.genesis

    def encode(self, ranges):
        return encode_piece({"genesis": self.genesis, "ranges": [str(number) for number in sorted(ranges)]})

    def _ranges(self, data):
        ranges = decode_piece(data, self.genesis, frozenset({"genesis", "ranges"}))["ranges"]
        if (type(ranges) is not list or not 0 < len(ranges) <= rules_for(self.genesis).self_window
                or not all(_range_text(value) for value in ranges)):
            raise ValueError("Malformed searched ranges")
        numbers = [int(value) for value in ranges]
        if any(low >= high for low, high in zip(numbers, numbers[1:])) or [str(n) for n in numbers] != ranges:
            raise ValueError("Searched ranges are not canonical")
        return numbers

    def _window(self):
        observed = self.service.window()
        return None if observed is None else set(observed[2])

    def _known(self, store, window):
        return (store.spent(None) | store.hinted()) & window

    def verify(self, data):
        try:
            numbers = self._ranges(data)
        except (ValueError, TypeError):
            return False
        if bytes(data) == self._own:
            # This node's own piece: the relay judges a local piece too before it announces it, and
            # a piece judged STALE is refused for good. Its own piece teaches this node nothing.
            return True
        store = self.service.store
        if store is None or store.rules.report_audits_from:
            return STALE
        try:
            window = self._window()
        except CoreObservationError:
            return None
        if window is None:
            return None
        # Nothing this node does not know already: refused without a strike, never asked again.
        return True if set(numbers) & window - self._known(store, window) else STALE

    def deliver(self, data):
        store, window = self.service.store, self._window()
        if store is None or window is None:
            raise ValueError("The searched ranges were not kept")
        store.learn(self._ranges(data), window)

    def pieces(self):
        store = self.service.store
        if store is None or store.rules.report_audits_from:
            return []
        try:
            window = self._window()
        except CoreObservationError:
            return []
        known = set() if window is None else self._known(store, window)
        self._own = self.encode(known) if known else None
        return [self._own] if self._own else []


def add_self_reservation_kind(relay, gateway):
    """Register the reservation kind on an issuer-free chain with a local Work identity; returns the
    service (also kept as gateway.self_reservations) or None on every other chain."""
    assignments = getattr(gateway, "ticket_assignments", None)
    if (not rules_for(gateway.genesis).self_reservation or assignments is None
            or assignments.self_store(gateway.genesis) is None):
        return None
    service = SelfReservationService(gateway)
    gateway.self_reservations = service

    def open_for():
        opened = getattr(gateway, "opened_at", 0.0)
        return 0.0 if opened is None else monotonic() - opened if opened else float("inf")
    assignments.self_store(gateway.genesis).open_for = open_for
    if relay is not None:
        service.announce = getattr(relay, "publish_soon", None)
        service.hear_first = getattr(relay, "hear_first", None)
        relay.add_kind(ReservationKind(service))
        relay.add_kind(ReservationEndKind(service))
        relay.add_kind(SearchedKind(service))
    return service
