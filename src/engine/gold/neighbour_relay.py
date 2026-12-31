"""Wire the neighbour relay (work_relay) into the engine, beside the gateway path.

Plan 81, section 16. The engine keeps one reader per direction of the Core's
Work transport:
  offers   _poll_native_work (gold_gateway_server) stays the only reader; a relay
           frame is answered there at once with NeighbourRelay.offer (an ack or
           an in-memory read: no executor, no gateway slot).
  replies  the ReplyRouter (native_work_transport) is the only reader; the relay
           registers each own exchange with it before sending, and its replies
           come back here through a queue, so a slow verification never delays
           the engine's own replies.
The relay uses at most 2 of the Core's 4 exchanges per neighbour and 16 of its
32 per direction: the engine's requests always find a free slot.

The built-in kind is "ticket", a signed active Work grant
(active_frontier.Grant), the same object the gateway path pulls from each
neighbour every 2 s. A received ticket goes where a pulled one goes today:
NativeActiveWork.receive. Every active ticket this node holds (issued here or
received by either path) is published into the relay. Other kinds (reports,
audits, Gold candidates, receipts and votes) each come from their own module
through NeighbourRelay.add_kind.
"""

from contextlib import nullcontext
from dataclasses import asdict
import json
import queue
from struct import unpack_from
import threading
from time import monotonic

from active_frontier import from_wire
from self_reservations import kept_reads
from work_relay import CONTROL_KINDS, EXCHANGE_LIFETIME, STALE, WorkRelay


TICKET = "ticket"
RELAY_SLOTS_PER_PEER = 2   # of the Core's 4 exchanges per neighbour
RELAY_SLOTS_TOTAL = 16     # own offers in flight to all neighbours together
HEAR_SECONDS = 5.0         # longest wait for the neighbours' reservations, once, when this node opens
PUBLISH_EVERY = 2.0        # seconds between sweeps of the local active tickets
_DRAIN = 64                # replies handled per turn before maintenance


def encode_ticket(scope, grant):
    """Canonical bytes of one signed ticket: the same ticket gives the same piece id everywhere."""
    return json.dumps({"genesis": scope.genesis, "epoch": scope.epoch, "grant": asdict(grant)},
                      sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii")


def decode_ticket(data):
    """(genesis, epoch, Grant) of a ticket piece; ValueError when malformed."""
    try:
        item = json.loads(bytes(data).decode("ascii"))
    except (UnicodeError, RecursionError) as error:
        raise ValueError("Malformed ticket piece") from error
    if type(item) is not dict or item.keys() != {"genesis", "epoch", "grant"}:
        raise ValueError("Malformed ticket piece")
    genesis, epoch = item["genesis"], item["epoch"]
    if type(genesis) is not str or type(epoch) is not str:
        raise ValueError("Malformed ticket scope")
    grant = from_wire(item["grant"])
    if bytes(data) != json.dumps(item, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii"):
        raise ValueError("Ticket piece is not canonical")
    return genesis, epoch, grant


def judge_ticket(active, data):
    """The relay verdict on a ticket piece against the current NativeActiveWork.

    True     valid and active on this node's branch.
    False    malformed, foreign chain, unrelated proof, bad signature, or a lie about
             its issuance time: its sender gets a strike.
    STALE    correctly signed, but its hour is over: refused without a strike.
    None     cannot judge now: another Work epoch, or it was issued on a block this
             node has not received (or after this node's head): checked again later.
    The checks are those of Frontier._validate, the gateway path's validation.
    """
    try:
        genesis, epoch, grant = decode_ticket(data)
    except (ValueError, TypeError, KeyError):
        return False
    scope, frontier = active.scope, active.frontier
    if genesis != scope.genesis:
        return False
    if epoch != scope.epoch:
        return None
    proof = bytes.fromhex(grant.proof)
    if (proof[-40:-8][::-1].hex() != epoch or unpack_from("<Q", proof[-8:])[0] != grant.ordinal
            or not frontier.owns(grant.issuer, grant.ordinal)):
        return False
    if not frontier.verify_signature(grant.issuer, grant.challenge(scope), grant.signature):
        return False
    if grant.deadline <= scope.mtp:
        return STALE
    if grant.mtp > scope.mtp:
        return None
    branch = frontier.branch_mtp(scope, grant.head)
    if branch is None:
        return None
    if branch != grant.mtp:
        return False
    return True if frontier.verify_native(scope, grant) else False


class RoutedTransport:
    """The relay's transport: own replies through the router, offers through the engine reader."""

    def __init__(self, rpc, router, deliver, neighbours=None):
        self.rpc, self.router, self.deliver, self.neighbours = rpc, router, deliver, neighbours

    def peers(self):
        ids = self.rpc.call("getpgnworkpeers", [])
        ids = [peer for peer in ids if type(peer) is int and peer >= 0] if type(ids) is list else []
        # A Light Miner connected to this node keeps no piece: it is no neighbour of the relay.
        return ids if self.neighbours is None else self.neighbours(ids)

    def send(self, peer, xid, reply, payload):
        if reply:
            return self.rpc.call("pgnworksend", [peer, xid, True, payload]) is True
        self.router.expect(peer, xid, self.deliver, lifetime=EXCHANGE_LIFETIME + 1.0)
        sent = False
        try:
            sent = self.rpc.call("pgnworksend", [peer, xid, False, payload]) is True
        finally:
            if not sent:
                self.router.forget(peer, xid)
        return sent

    def poll(self, reply, wait_ms, peer=None, id=None):
        return None  # never read here: the engine reader and the router own both directions


class NeighbourRelay:
    """The relay for one engine: verify and deliver tickets, publish local ones, drive the exchanges.

    current_active() returns the NativeActiveWork of the accepted head, or None
    when this node has no signed Work frontier (it may raise: counted as None)."""

    def __init__(self, rpc, router, current_active, *, relay_options=None, neighbours=None, sweep_head=None,
                 opened_at=None):
        self.current_active = current_active
        self.opened_at = opened_at or (lambda: 0.0)  # LightGateway.opened_at
        self._opened, self._opened_turn, self._heard, self._hearing = None, 0.0, None, threading.Condition()
        self.sweep_head = sweep_head or nullcontext  # around each list of a sweep (LightGateway.sweep_head)
        self.inbox = queue.SimpleQueue()
        self.transport = RoutedTransport(rpc, router, self.inbox.put, neighbours)
        options = dict(max_per_peer=RELAY_SLOTS_PER_PEER, max_in_flight=RELAY_SLOTS_TOTAL)
        options.update(relay_options or {})
        self.relay = WorkRelay(self.transport, self.verify, on_piece=self.on_piece, wake_keys=self.wake_keys, **options)
        self.stats = dict.fromkeys(("offers", "replies", "tickets_in", "ticket_refused", "tickets_held", "errors"), 0)
        self.kinds = {}  # other kinds of piece, by name: see add_kind
        self._stop = threading.Event()
        self._threads = []
        self._next_publish = 0.0
        self._next_urgent = 0.0
        self._work_due = threading.Event()  # something came for the costly half

    # ------------------------------------------------------------ relay callbacks
    def _active(self):
        try:
            return self.current_active()
        except Exception:
            return None

    def wake_for(self, keys):
        """WorkRelay.wake_for, the driver woken at once."""
        self.relay.wake_for(keys)
        self.inbox.put(None)

    def reannounce(self, names):
        """Announce again the held pieces of these kinds to every neighbour (see WorkRelay.reannounce)."""
        count = self.relay.reannounce(names)
        if count:
            self.inbox.put(None)  # wake the driver: the announcements leave at its next turn
        return count

    def add_kind(self, handler):
        """Carry one more kind of piece. handler has .name, .verify(data) -> True/False/None/STALE,
        .deliver(data) (raises when refused) and .pieces() -> iterable of bytes held locally.
        Each kind lives in its own module (plan 81, section 16) and is registered by the engine."""
        if handler.name == TICKET or handler.name in self.kinds:
            raise ValueError("Kind already carried: %s" % handler.name)
        self.kinds[handler.name] = handler
        for key in ("in", "refused", "held"):
            self.stats.setdefault("%s_%s" % (handler.name, key), 0)
        return handler

    def wake_keys(self, kind, data):
        """What a piece waits for and what it brings (WorkRelay's keyed wake), from its kind when the kind says."""
        handler = self.kinds.get(kind)
        keys = getattr(handler, "wake_keys", None)
        return keys(data) if keys is not None else ((), ())

    def verify(self, kind, data):
        if kind != TICKET:
            handler = self.kinds.get(kind)
            if handler is None:
                return STALE  # a kind this node does not carry: never asked again, no strike
            try:
                return handler.verify(data)
            except Exception:
                return None  # the check itself failed: judged again later, nobody is struck
        active = self._active()
        if active is None:
            return None
        return judge_ticket(active, data)

    def on_piece(self, hexid, kind, data):
        """False when the application could not take the piece now: the relay offers it again (work_relay
        REDELIVER_DELAYS), it never asks the network again for a piece it marked seen."""
        if kind != TICKET:
            handler = self.kinds.get(kind)
            if handler is None:
                return None
            try:
                handler.deliver(data)
                self.stats["%s_in" % kind] += 1
            except Exception:
                self.stats["%s_refused" % kind] += 1
                return False
            return True
        try:
            active = self.current_active()
            if active is None:
                raise ValueError("No signed Work frontier on this node")
            _, _, grant = decode_ticket(data)
            active.receive({"scope": asdict(active.scope), "grants": [asdict(grant)]})
            self.stats["tickets_in"] += 1
        except Exception:
            # The head moved since the verdict, or the frontier refused it: the gateway pull still runs.
            self.stats["ticket_refused"] += 1

    # ------------------------------------------------------------ engine entry points
    def offer(self, peer, identity, payload):
        """Answer one relay offer at once (called in the engine's offer reader). Returns the reply text."""
        self.stats["offers"] += 1
        answer = self.relay.handle_offer(peer, identity, payload)
        self.inbox.put(None)  # wake the driver: a new inv may want a get now
        return answer

    def publish_tickets(self):
        """Publish every active ticket this node holds; the relay skips those it has already."""
        with self.sweep_head():
            active = self.current_active()
        if active is None:
            return 0
        count = 0
        for grant in active.frontier.observed(active.scope):
            if self.relay.publish(TICKET, encode_ticket(active.scope, grant), flush=False) is not None:
                count += 1
        self.stats["tickets_held"] = count
        return count

    def publish_kinds(self, control=None):
        """Publish the pieces every other carried kind holds; the relay skips those it has already. control: only
        (True) or never (False) the lease ends, reservations and audit takes, which the network thread publishes."""
        total = 0
        for name, handler in list(self.kinds.items()):
            if control is not None and (name in CONTROL_KINDS) != control:
                continue
            count = 0
            try:
                with self.sweep_head():  # a list may be made as it is read
                    for data in handler.pieces():
                        if self.relay.publish(name, bytes(data), flush=False) is not None:
                            count += 1
            except Exception:
                self.stats["errors"] += 1
            self.stats["%s_held" % name] = count
            total += count
        return total

    def hear_first(self):
        """Wait, HEAR_SECONDS at most, for the reservations the neighbours hold when this node has just opened: a ticket
        drawn before them can be one another miner computes (bench diff152-4h, 27 Dec 2026: 1000 tickets free where the
        network had 904, and one ticket computed twice)."""
        if self._threads:
            with self._hearing:
                self._hearing.wait_for(lambda: self._heard is not None and self._heard == self.opened_at(), HEAR_SECONDS)

    def _open(self):
        """Before each network turn: a node that opens only notes what its neighbours hold, and asks once it can judge."""
        opened = self.opened_at()
        if opened != self._opened:
            if self._opened is not None:
                self.relay.forget_heard()
            self._opened, self._opened_turn = opened, monotonic()
            if opened is not None:
                self.relay.judge_again()
        self.relay.only_notes = opened is None

    def _listen(self):
        """After each network turn: say when the neighbours have been heard since this node opened."""
        opened = self._opened
        if opened is not None and self._heard != opened and (
                monotonic() - self._opened_turn >= HEAR_SECONDS or self.relay.heard()):
            with self._hearing:
                self._heard = opened
                self._hearing.notify_all()

    def publish_soon(self):
        """Publish this node's new reservation, lease end or audit take at once, and sweep the rest at the next turn."""
        self._next_publish = self._next_urgent = 0.0
        self.inbox.put(None)

    def step(self, wait=0.25):
        """One turn of both halves."""
        handled = self.network_turn(wait)
        self.work_turn(0)
        return handled

    def network_turn(self, wait=0.25):
        """Own replies, then what is urgent: this node's own and the neighbours' reservations, lease ends and audit
        takes. Never a costly piece: those go to work_turn, on the other thread."""
        try:
            message = self.inbox.get(timeout=wait) if wait > 0 else self.inbox.get_nowait()
        except queue.Empty:
            message = None
        else:
            self._work_due.set()
        handled = 0
        while True:
            if message is not None:
                handled += 1
                self.stats["replies"] += 1
                self.relay.handle_reply(message["peer"], message["id"], message["payload"])
            if handled >= _DRAIN:
                break
            try:
                message = self.inbox.get_nowait()
            except queue.Empty:
                break
        now = monotonic()
        self._open()
        try:
            if now >= self._next_urgent:
                self._next_urgent = now + PUBLISH_EVERY
                self.publish_kinds(control=True)
            self.relay.control_turn()
        finally:  # a turn that fails holds no ticket past HEAR_SECONDS
            self._listen()
        return handled

    def work_turn(self, wait=0.25):
        """A periodic publish sweep, then the costly pieces: reports, audits, Golds and near misses."""
        self._work_due.wait(wait)
        self._work_due.clear()
        now = monotonic()
        if now >= self._next_publish:
            self._next_publish = now + PUBLISH_EVERY
            try:
                self.publish_tickets()
            except Exception:
                self.stats["errors"] += 1
            self.publish_kinds(control=False)
            # The sweep's new pieces leave now, together, before maintenance judges and stores what neighbours sent
            # (WIZZ zero-doublon18, 20 Dec 2026: a node's own reservation waited about 4 s behind that work).
            self.relay.flush()
        self.relay.maintain()
        self.relay.flush()

    def _run(self, turn):
        with kept_reads():
            while not self._stop.is_set():
                try:
                    turn()
                except Exception:
                    self.stats["errors"] += 1
                    self._stop.wait(.2)

    def start(self):
        self._stop.clear()
        # A report's delivery stages it in the node's database: one writer thread, never the relay's (bench
        # zero-doublon34, 20 Dec 2026: up to 2 s each, a reservation 3 s late behind them). Bench zero-doublon40 (WIZZ,
        # 20 Dec 2026) ran without it: the relay thread held 6 s behind report writes and a reservation reached node B
        # 9 s late. Its two side effects stay fixed in WorkRelay: a take waiting for the report is woken once the
        # report is written (3a7301d0, bench 37), and an answer that reaches a report during a block is never lost
        # (autonomous_rounds, benches 39 and 40).
        self.relay.background_kinds = frozenset({"report"})
        self._threads = [threading.Thread(target=self._run, args=(turn,), name=name, daemon=True)
                         for name, turn in (("gold-neighbour-network", self.network_turn),
                                            ("gold-neighbour-relay", self.work_turn))]
        for thread in self._threads:
            thread.start()

    def stop(self, timeout=3.0):
        self._stop.set()
        self.inbox.put(None)
        self._work_due.set()
        for thread in self._threads:
            thread.join(timeout)
        self._threads = []
