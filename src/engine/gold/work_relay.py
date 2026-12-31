"""Neighbour-to-neighbour relay of signed pieces over Core's native Work transport.

Plan 81 (sections 14 and 15): no HTTPS gateway and no public relay. Every full
node relays signed pieces (tickets, reports, audits, receipts) to its direct
Core neighbours only, through the `-pgnworkp2p` request/response transport,
with an inv/getdata exchange:

  inv  (offer)  many piece hashes and sizes in one frame; answered at once
                with an ack, so the slot is freed without waiting.
  get  (offer)  the hashes this node lacks; answered at once with the pieces
                that fit in one 64 KB reply ("data"), the hashes that did not
                fit ("r": ask again now) and the hashes sent to this neighbour
                less than one exchange lifetime ago ("w": ask again later).

A piece is identified by sha256(kind || 0x00 || bytes): the kind is bound to
the identity, so a neighbour cannot make a valid piece fail as another kind
and poison its hash. A received piece is checked by the caller-supplied
verify(kind, bytes) before it is stored or announced. verify answers True
(valid), False (invalid: the hash is never requested again and the sender gets
a strike), STALE (valid once but out of time, e.g. an expired ticket hour:
refused the same way, without a strike) or None (cannot judge now, e.g. it refers to a block not received
yet: the piece is kept aside and checked again after 1, 2, 4 ... 32 s, then
dropped quietly; no strike). An exception in verify counts as None.

Every hash is announced at most once to each neighbour and requested from at
most one neighbour at a time. Its bytes go to a given neighbour once, again
only if that neighbour asks after a full exchange lifetime (lost reply), and
at most 3 times. A requested hash that does not come back is asked from the
other neighbours that know it; it never silently vanishes. A neighbour with
8 strikes within the last hour is not listened to until they age out.

Transport rules honoured (pgn/work_transport.h): at most 4 exchanges in flight
per neighbour and per direction, 32 per direction, 15 s lifetime; a received
offer keeps its slot until it is answered, an own offer until its reply is
polled. Hence: every offer is answered immediately, own replies are polled
immediately, at most max_per_peer (4 by default) own offers per neighbour are
outstanding, and a full neighbour never blocks the others (its work stays
queued, the others go on). A relay sharing the Core with other Work exchanges
(the engine) takes a lower max_per_peer and max_in_flight (own offers in flight
over all neighbours, 32 by default), so those always find a free slot. A
neighbour that leaves 2 own offers in a row unanswered (an engine without this
relay) is backed off: one probe offer at a time, after 15 s, then 30 s, 60 s
... up to 10 min; its first answer lifts the backoff.

Memory is bounded: an LRU of seen hashes, caps on stored pieces and bytes and
on pieces waiting for a verdict, and per-neighbour caps on the announce queue,
the wanted list, the remembered hashes and the strikes.

Pure stdlib. The transport is injected; it needs:
  peers() -> iterable of peer ids
  send(peer, id, reply, payload) -> bool         (pgnworksend)
  poll(reply, wait_ms, peer=None, id=None) -> {"peer", "id", "payload"} | None   (pgnworkpoll)
Drive it either with step() from an existing loop (one thread, no wait), or
with start()/stop(), which run two pollers blocking in the Core for up to
250 ms each (one for offers, one for own replies) instead of tight polling.
"""

import base64
import binascii
from collections import OrderedDict, deque
import hashlib
import json
import queue
import re
from secrets import token_hex
import threading
import time


SCHEMA = "pgnrelay1"
MAX_FRAME = 64 * 1024          # Core MAX_PAYLOAD
MAX_PIECE = 48000              # base64 of one piece plus framing fits one 64 KB reply
MAX_PER_PEER = 4               # Core MAX_PER_PEER, own offers in flight per neighbour
MAX_IN_FLIGHT = 32             # Core limit per direction, own offers in flight in total
SILENT_AFTER = 2               # unanswered own offers in a row after which a neighbour is backed off
SILENT_BACKOFF = 15.0          # first backoff, seconds; doubled at each further unanswered offer
SILENT_BACKOFF_MAX = 600.0     # longest backoff, seconds
EXCHANGE_LIFETIME = 15.0       # Core EXCHANGE_LIFETIME, seconds
INV_MAX = 800                  # hashes per inv frame (about 57 KB)
GET_MAX = 512                  # hashes per get frame
FULL_BACKOFF = 0.05            # seconds before trying a refusing neighbour again
PEER_REFRESH = 1.0             # seconds between peer list reads
INVALID_LIMIT = 8              # strikes within STRIKE_WINDOW after which a neighbour's announces are ignored
STRIKE_WINDOW = 3600.0         # seconds a strike is remembered
MISS_LIMIT = 32                # announced hashes not delivered within STRIKE_WINDOW after which a neighbour is asked last
RESEND_LIMIT = 3               # sends of one piece to one neighbour, at least one lifetime apart
# An urgent piece asked of a neighbour that has not delivered it within this time is asked of another one that
# announced it, as Bitcoin Core asks a block of another peer after BLOCK_STALLING_TIMEOUT_DEFAULT (2 s). Without it
# a lost exchange cost EXCHANGE_LIFETIME, then the silent backoff (WIZZ bench, 19 Dec 2026: a reservation 70 s late).
URGENT_STALL = 2.0
RETRY_DELAYS = (1, 2, 4, 8, 16, 32)  # seconds before checking again a piece verify could not judge
# A control piece then waits for what it needs (its report, its lease), woken by it, no longer than a ticket lives
# (Astra, 20 Dec 2026: a take was dropped at 63 s, its report came at 64 s and a second miner got that audit).
CONTROL_WAIT = 3600
# Synergy Claude, Fable, Astra (20 Dec 2026): a piece waiting for another one (a take for its report) is judged
# again as soon as a piece is delivered, not up to 32 s later; at most every WAKE_EVERY seconds, never costing a try.
# Only urgent pieces still in their first wait (tries 0, under a second old) are woken, and their deadline is kept: a piece
# waiting for a block (a rosette before its audit is in one) keeps its timer, so a wake never re-judges the whole
# waiting room (Astra, review of 20 Dec 2026: unbounded work on the relay's single thread).
WAKE_EVERY = 0.2
WAKE_MAX = 64         # urgent pieces judged again per wake, oldest deadline first
# A piece the application could not take (its handler failed) is offered to it again, here, never asked again from
# the network: the relay already marked it seen (Astra, 20 Dec 2026: one failed delivery lost a report for good).
REDELIVER_DELAYS = (0.5, 1, 2, 4)
MAX_REDELIVER = 1024
MAX_BACKGROUND = 256  # deliveries waiting for the writer thread; past it, delivered on the relay's thread
# Kinds judged and delivered first in one data reply: a take whose report comes in the same reply sees it.


# Lease ends and reservations are judged first in a turn: cheap (10 to 35 ms), and their spread is what the bench
# times; a report's judgement costs more (WIZZ zero-doublon20, 20 Dec 2026: a lease end waited 3 s behind reports in
# one turn). Takes come after reports, so a take judged after its report sees it.
_RANK = {"reservation-end": 0, "reservation": 1, "report": 2}
URGENT_HOLD = 0.2  # seconds an urgent piece stored in a turn may wait for the next ones before it leaves


def _rank(kind):
    """Order of judgement in one turn: lease ends, reservations, reports, the other urgent pieces, the rest."""
    return _RANK.get(kind, 3 if kind in URGENT_KINDS else 4)


class _Wake:
    """What was brought since the last wake, and the pending pieces woken but past WAKE_MAX: one per thread that judges
    pending pieces again (WorkRelay.control_turn, maintain)."""

    def __init__(self):
        self.woken, self.at, self.given, self.queue = False, float("-inf"), set(), OrderedDict()

    def give(self, keys):
        self.given |= keys
        if len(self.given) > 4096:
            self.given = set(list(self.given)[-4096:])


class _Outbox:
    """The urgent pieces stored in one turn: the first leaves at once, the next ones together, none held more than
    URGENT_HOLD of further work (Astra, NO-GO of 20 Dec 2026: one frame per piece used up the control lane)."""

    def __init__(self, relay):
        self.relay, self.unsent, self.sent_at = relay, False, None

    def stored(self, kind):
        if kind in URGENT_KINDS:
            self.unsent = True
            if self.sent_at is None:
                self.out()

    def due(self, kind=None):
        """Before the next judgement: what waits leaves if it waited URGENT_HOLD, or if the next piece is costly
        (ranked after reservations), so URGENT_HOLD is a ceiling (Astra, 20 Dec 2026: 700 ms, 50 ms and 700 ms of
        judgements held the second piece 700 ms)."""
        if self.unsent and (self.relay.clock() - self.sent_at >= URGENT_HOLD or (kind is not None and kind not in CONTROL_KINDS)):
            self.out()

    def out(self):
        if self.unsent:
            self.relay.flush()
            self.unsent, self.sent_at = False, self.relay.clock()


def _tiers(items, kind_of):
    """The items grouped by rank, in order; each rank keeps its arrival order."""
    ranks = {}
    for item in items:
        ranks.setdefault(_rank(kind_of(item)), []).append(item)
    return [ranks[r] for r in sorted(ranks)]
# The node that publishes an urgent piece puts it in its inv (field "p"), as BIP 152 sends a block unasked to its
# high-bandwidth peers: one round trip less, and a lost reply no longer costs a stall. Relayed pieces keep inv/get
# (Astra, measured: origin only is the best trade on a full mesh). An older node ignores "p" and asks with a get.
MAX_BODIES = 1024
# A control lane (Astra, synergy of 20 Dec 2026; bench zero-doublon9: a reservation 7 s late at D): when a neighbour's
# own exchanges are all taken by ordinary pieces, an urgent piece first in its queue still leaves at once, alone in
# its frame, on one reserved exchange per neighbour (and CONTROL_TOTAL over all), within the Core's own limits.
CONTROL_SLOTS = 1
CONTROL_TOTAL = 8
STALE = "stale"               # verify answer: valid once, now out of time; refused without a strike
_FRAME_SLACK = 96              # JSON envelope of a data reply
_KIND = re.compile(r"[a-z][a-z0-9_-]{0,31}\Z")
_HEX = re.compile(r"(?:[0-9a-f]{64})+\Z")
_PREFIX = '{"v":"%s",' % SCHEMA
_HAVE, _REJECTED = 1, 2


def piece_id(kind, data):
    """sha256(kind || 0x00 || bytes), 32 raw bytes."""
    return hashlib.sha256(kind.encode("ascii") + b"\x00" + data).digest()


def is_relay_frame(payload):
    """True for a payload of this relay, so a shared Work poller can route it here."""
    return isinstance(payload, str) and payload.startswith(_PREFIX)


# Pieces that jump every queue, like blocks before transactions in Bitcoin (BIP 152) or control traffic in QoS.
# A ticket reservation must reach every node before another miner draws the same range: on the 19 Dec 2026
# bench it waited behind thousands of audit pieces (median 16 s, up to 224 s) and tickets were computed twice.
# The inv frame names them in an optional "u" list (indexes): an older node ignores it and keeps its order.
# An audit take is the same signal for an audit ("this miner computes it"): late, a second miner takes the same
# audit (same bench, 6 of the last 7 benches: audits computed by two miners at the same time).
# A take or an answer is of no use at a node that does not know its report yet: the report goes first too
# (bench zero-doublon5, 19 Dec 2026: node A did not know a report B and C had for over a minute).
URGENT_KINDS = frozenset({"reservation", "reservation-end", "report", "taken-audit", "taken-audit-search",
                          "audit-grant", "audit-computing"})
# A new answer stops another take. Only its first local announcement may carry the body.
ANSWER_KINDS = frozenset({"deposit-answer", "prior-answer", "open-answer"})
# The cheap urgent pieces that keep two miners off one piece of work: lease ends, reservations and audit takes. They alone
# use the reserved exchange and the network thread (bench zero-doublon27, 20 Dec 2026: with the takes left out of the control
# lane, a take never reached node C, and a second miner began the same audit there 11 s later).
CONTROL_KINDS = frozenset({"reservation-end", "reservation", "taken-audit", "taken-audit-search", "audit-grant",
                           "audit-computing"})


def _frame(kind, **fields):
    text = json.dumps({"v": SCHEMA, "t": kind, **fields}, separators=(",", ":"), ensure_ascii=True)
    if len(text) > MAX_FRAME:
        raise AssertionError("relay frame exceeds the Work transport limit")
    return text


def _hashes(text, limit):
    if not isinstance(text, str) or not text or _HEX.fullmatch(text) is None or len(text) > 64 * limit:
        raise ValueError("bad hash list")
    raw = bytes.fromhex(text)
    return [raw[i:i + 32] for i in range(0, len(raw), 32)]


def _check_piece(kind, data):
    if not isinstance(kind, str) or _KIND.fullmatch(kind) is None:
        raise ValueError("piece kind must match [a-z][a-z0-9_-]{0,31}")
    if not isinstance(data, (bytes, bytearray)) or not 0 < len(data) <= MAX_PIECE:
        raise ValueError(f"piece must hold 1 to {MAX_PIECE} bytes")


def _b64_len(size):
    return 4 * ((size + 2) // 3)


class _Lru:
    """Bounded mapping, oldest first; a write refreshes the key."""
    __slots__ = ("cap", "items")

    def __init__(self, cap):
        self.cap = cap
        self.items = OrderedDict()

    def add(self, key, value=True):
        self.items[key] = value
        self.items.move_to_end(key)
        while len(self.items) > self.cap:
            self.items.popitem(last=False)

    def get(self, key):
        return self.items.get(key)

    def discard(self, key):
        self.items.pop(key, None)

    def __contains__(self, key):
        return key in self.items

    def __len__(self):
        return len(self.items)


def _remember(index, h, cap=2048):
    index[h] = None
    while len(index) > cap:
        index.popitem(last=False)


def _live(index, queue):
    """The hashes of an urgent index still in their queue, in index order; the others leave the index."""
    alive = [h for h in index if h in queue]
    if len(alive) != len(index):
        for h in [h for h in index if h not in queue]:
            del index[h]
    return alive


def _urgent_ahead(queue, index):
    for h in reversed(_live(index, queue)):
        queue.move_to_end(h, last=False)


def _evict(queue, index, last=False):
    """Drop one hash of a full queue: the oldest ordinary one (or the newest with last), never an urgent one while an
    ordinary one is left (Astra, 20 Dec 2026)."""
    for h in (reversed(queue) if last else iter(queue)):
        if h not in index:
            del queue[h]
            return
    h, _ = queue.popitem(last=last)
    index.pop(h, None)


class _Peer:
    __slots__ = ("known", "sent", "invq", "wanted", "outstanding", "blocked_until", "strikes", "silent", "quiet_until",
                 "misses", "urgent_inv", "urgent_get", "spoke")

    def __init__(self, cap):
        self.known = _Lru(cap)       # hashes this neighbour has or was told about
        self.sent = _Lru(cap)        # hash -> (last send time, sends) of bytes to this neighbour
        self.invq = OrderedDict()    # hashes to announce to it, oldest first
        self.wanted = OrderedDict()  # hash -> (size, not before) it announced and we lack
        # The urgent hashes of each queue, wherever they sit in it (Astra, NO-GO of 20 Dec 2026): the control lane
        # finds them without scanning 8192 entries, and a full queue never drops one. Kept lazily: a hash no longer
        # in its queue is dropped at the next look.
        self.urgent_inv = OrderedDict()
        self.urgent_get = OrderedDict()
        self.outstanding = {}        # own exchange id -> (type, [(hash, size)], deadline)
        self.blocked_until = 0.0
        self.spoke = False           # it has announced what it holds (see heard)
        self.silent = 0              # own offers unanswered in a row (an old engine never answers)
        self.quiet_until = 0.0       # backed off until then: one probe offer at a time, then wait again
        self.strikes = deque(maxlen=4 * INVALID_LIMIT)  # times of invalid pieces from it
        self.misses = deque(maxlen=4 * MISS_LIMIT)      # times it was asked for a hash it announced and sent nothing


class WorkRelay:
    def __init__(self, transport, verify, *, on_piece=None, clock=time.monotonic,
                 max_pieces=4096, max_bytes=32 << 20, max_seen=65536,
                 max_known=16384, max_queue=8192, max_pending=1024, max_pending_bytes=8 << 20,
                 max_per_peer=MAX_PER_PEER, max_in_flight=MAX_IN_FLIGHT, wake_keys=None):
        if max_seen < max_pieces:
            raise ValueError("max_seen must cover max_pieces")
        if type(max_per_peer) is not int or not 1 <= max_per_peer <= MAX_PER_PEER:
            raise ValueError(f"max_per_peer must be 1 to {MAX_PER_PEER}")
        if type(max_in_flight) is not int or not 1 <= max_in_flight <= MAX_IN_FLIGHT:
            raise ValueError(f"max_in_flight must be 1 to {MAX_IN_FLIGHT}")
        self.max_per_peer = max_per_peer  # own offers in flight per neighbour; the rest is left to the engine
        self.max_in_flight = max_in_flight  # own offers in flight over all neighbours
        self.transport = transport
        self.verify = verify
        self.on_piece = on_piece
        self.clock = clock
        self.max_pieces, self.max_bytes = max_pieces, max_bytes
        self.max_known, self.max_queue = max_known, max_queue
        self.max_pending, self.max_pending_bytes = max_pending, max_pending_bytes
        self._store = OrderedDict()       # hash -> (kind, bytes), oldest first
        self._store_bytes = 0
        self._seen = _Lru(max_seen)       # hash -> _HAVE | _REJECTED
        self._pending = OrderedDict()     # hash -> (kind, bytes, source, tries, next check): verdict not yet
        self._pending_bytes = 0
        self._in_flight = {}              # hash -> peer asked for it
        self._urgent = _Lru(4096)         # hashes a neighbour announced as urgent: they stay first if asked again
        self._own = _Lru(4096)            # urgent pieces published here: their inv carries them (BIP 152 style)
        self._bodies = deque()            # (peer, hash, kind, bytes) carried by an inv, judged by the driver
        # Two threads share this relay: control_turn (the network: expiries, lease ends, reservations, audit takes)
        # never runs a costly piece, maintain judges and delivers those. Each has its own wake.
        self._wakes = {True: _Wake(), False: _Wake()}
        # Keyed wake (Astra, 20 Dec 2026; as Bitcoin Core's orphanage re-examines only the orphans of a parent that
        # arrived): wake_keys(kind, data) -> (keys the piece waits for, keys it brings). A delivery wakes only the
        # pending pieces waiting for one of its keys. Without wake_keys, urgent pieces are woken as before.
        self.wake_keys = wake_keys
        self._waits = {}                  # pending hash -> the keys it waits for
        self._redeliver = deque()  # (due, tries, h, kind, data): deliveries the application refused for now
        # Kinds whose delivery writes to the node's database and may wait seconds for its lock (bench zero-doublon34,
        # 20 Dec 2026: a report's staging up to 2 s on the relay's single thread, a reservation 3 s late behind it).
        # Set by the node's driver: delivered in order by one writer thread, never on the relay's thread.
        self.background_kinds = frozenset()
        self._writes, self._writer = queue.Queue(MAX_BACKGROUND), None
        self._peers = {}                  # peer id -> _Peer
        self.only_notes = False           # this node cannot judge a piece yet: what neighbours announce is noted, not asked
        self._next_refresh = 0.0
        self._rr = 0
        self._lock = threading.RLock()
        self.stats = dict.fromkeys((
            "published", "received", "invalid", "duplicate", "unrequested", "bad_frame",
            "inv_frames", "inv_hashes", "get_frames", "get_hashes", "data_frames", "data_pieces",
            "resent", "resend_refused", "not_yet", "stale", "dropped_pending", "verify_error", "missed", "asked_last",
            "full", "send_error", "expired", "silent_backoff", "stalled", "dropped", "stray_reply", "peer_lost", "errors", "bodies_in", "bodies_out", "woken", "redelivered", "undelivered",
            "background", "writer_full"), 0)

    # ---------------------------------------------------------------- queries
    def has(self, hexid):
        return bytes.fromhex(hexid) in self._store

    def get(self, hexid):
        return self._store.get(bytes.fromhex(hexid))

    def snapshot(self):
        """Sizes of every bounded structure, for tests and the journal."""
        with self._lock:
            return dict(
                pieces=len(self._store), bytes=self._store_bytes, seen=len(self._seen),
                pending=len(self._pending), pending_bytes=self._pending_bytes,
                in_flight=len(self._in_flight), peers=len(self._peers),
                known=max((len(p.known) for p in self._peers.values()), default=0),
                sent=max((len(p.sent) for p in self._peers.values()), default=0),
                invq=max((len(p.invq) for p in self._peers.values()), default=0),
                wanted=max((len(p.wanted) for p in self._peers.values()), default=0),
                outstanding=max((len(p.outstanding) for p in self._peers.values()), default=0))

    # ---------------------------------------------------------------- verdicts
    def _judge(self, kind, data):
        """verify() as True, False, STALE or None (cannot judge now); an exception counts as None.

        STALE: the piece was valid but its time is over (an expired ticket hour). It is
        refused like False, but the neighbour who relayed it in good faith gets no strike."""
        try:
            verdict = self.verify(kind, data)
        except Exception:
            with self._lock:
                self.stats["verify_error"] += 1
            return None
        if verdict is None or verdict is STALE or verdict == STALE:
            return None if verdict is None else STALE
        return bool(verdict)

    def _refuse(self, h, verdict, source, now):
        """A piece judged False or STALE: never asked again; only False strikes the sender."""
        self._seen.add(h, _REJECTED)
        if verdict is False:
            self.stats["invalid"] += 1
            if source is not None:
                self._strike(source, now)
        else:
            self.stats["stale"] += 1

    def _strike(self, peer, now):
        state = self._peers.get(peer)
        if state is not None:
            state.strikes.append(now)

    @staticmethod
    def _muted(state, now):
        while state.strikes and state.strikes[0] <= now - STRIKE_WINDOW:
            state.strikes.popleft()
        return len(state.strikes) >= INVALID_LIMIT

    def _hold(self, h, kind, data, source, tries, now, due=None):
        """Keep a piece verify could not judge yet; check it again later, a bounded number of times.

        Such a piece earns no strike (an honest neighbour may send it before our Core has the block
        it needs), so the waiting room is shared fairly: one neighbour holds at most an eighth of it,
        and when it is full the neighbour holding the most loses its oldest piece. Before, a single
        neighbour sending pieces nobody can judge pushed every honest one out (hostile-peer audit, I2).
        Our own pieces (no source) are never pushed out by a neighbour's.
        """
        delays = RETRY_DELAYS + (CONTROL_WAIT,) if kind in CONTROL_KINDS else RETRY_DELAYS
        if tries >= len(delays):
            self.stats["dropped_pending"] += 1
            return
        previous = self._pending.pop(h, None)
        if previous is not None:
            # Received again while being judged (_recheck_pending releases the lock): replace it,
            # counting its bytes once; our own piece keeps its protection.
            self._pending_bytes -= len(previous[1])
            if previous[2] is None:
                source = None
        self._pending[h] = (kind, data, source, tries, now + delays[tries] if due is None else due)
        self._pending_bytes += len(data)
        if self.wake_keys is not None:
            self._waits[h] = self._keys(kind, data)[0]
            if len(self._waits) > 2 * len(self._pending) + 64:
                self._waits = {key: value for key, value in self._waits.items() if key in self._pending}
        self.stats["not_yet"] += 1
        if source is not None:
            share, share_bytes = max(8, self.max_pending // 8), max(MAX_PIECE, self.max_pending_bytes // 8)
            mine = [(key, len(entry[1])) for key, entry in self._pending.items() if entry[2] == source]
            held, held_bytes = len(mine), sum(size for _, size in mine)
            for key, size in mine:
                if held <= share and held_bytes <= share_bytes:
                    break
                self._drop_pending(key)
                held, held_bytes = held - 1, held_bytes - size
        while self._pending and (len(self._pending) > self.max_pending or self._pending_bytes > self.max_pending_bytes):
            counts = {}
            for entry in self._pending.values():
                if entry[2] is not None:
                    counts[entry[2]] = counts.get(entry[2], 0) + 1
            heaviest = max(counts, key=counts.get) if counts else None
            self._drop_pending(next(key for key, entry in self._pending.items() if entry[2] == heaviest))

    def _drop_pending(self, key):
        _, data, *_ = self._pending.pop(key)
        self._pending_bytes -= len(data)
        self.stats["dropped_pending"] += 1

    def _wake_pending(self):
        """An urgent piece was delivered: the pieces waiting for it are judged again at the next turn."""
        with self._lock:
            self._bring((), woken=True)

    def _bring(self, keys, woken=False):
        for wake in self._wakes.values():
            wake.give(set(keys))
            wake.woken = wake.woken or woken

    def _recheck_pending(self, now, control=False):
        wake = self._wakes[control]
        with self._lock:
            woken = wake.woken and bool(self._pending) and now - wake.at >= WAKE_EVERY
            if woken:
                wake.woken, wake.at = False, now
                self.stats["woken"] += 1
            # Woken: urgent pieces only (a take waiting for its report). Each judgement of a rosette, an audit or a
            # report may ask Core; woken five times a second they filled the relay's single thread at 25 miners
            # (benches zero-doublon10 and 11 on WIZZ: rosettes past their two Golds, reservations up to 8 s).
            # Any tries (Astra: a reservation waiting for its owner's report was judged again only at 1, 3, 7, 15,
            # 31 and 63 s), at most WAKE_MAX, the absolute deadline kept: a wake never lengthens a piece's life.
            due = [h for h, entry in self._pending.items() if entry[4] <= now and (entry[0] in CONTROL_KINDS) == control]
            if woken and self.wake_keys is not None:
                given, wake.given = wake.given, set()
                for h in sorted((h for h, entry in self._pending.items() if (entry[0] in CONTROL_KINDS) == control
                                 and entry[4] > now and not self._waits.get(h, frozenset()).isdisjoint(given)),
                                key=lambda h: self._pending[h][4]):
                    wake.queue.setdefault(h)
                # At most WAKE_MAX a turn (Astra): the rest keep their wake for the next turns, never judged twice
                # for one delivery; a piece judged or dropped meanwhile leaves the queue.
                taken = 0
                while wake.queue and taken < WAKE_MAX:
                    h, _ = wake.queue.popitem(last=False)
                    if h in self._pending and self._pending[h][4] > now:
                        due.append(h)
                        taken += 1
                if wake.queue:
                    wake.woken = True
            elif woken:
                due += sorted((h for h, entry in self._pending.items() if entry[4] > now and entry[0] in URGENT_KINDS
                               and (entry[0] in CONTROL_KINDS) == control),
                              key=lambda h: self._pending[h][4])[:WAKE_MAX]
            early = {h for h in due if self._pending[h][4] > now}
            entry_due = {h: self._pending[h][4] for h in early}
            entries = [(h, self._pending.pop(h)) for h in due]
            for h, entry in entries:
                self._pending_bytes -= len(entry[1])
                self._waits.pop(h, None)
        if not entries:
            return
        outbox = _Outbox(self)  # each piece stored as soon as judged, sent as _judge_bodies sends (Astra, 20 Dec)
        for tier in _tiers(entries, lambda e: e[1][0]):
            delivered = []
            for h, (kind, data, source, tries, _) in tier:
                outbox.due(kind)
                verdict = self._judge(kind, data)
                with self._lock:
                    if h in self._store or h in self._seen:
                        continue
                    if verdict is True:
                        self._accept(h, kind, data, source=source)
                        if source is None:
                            self.stats["published"] += 1
                        else:
                            self.stats["received"] += 1
                            delivered.append((h, kind, data))
                    elif verdict is False or verdict == STALE:
                        self._refuse(h, verdict, source, now)
                    else:
                        self._hold(h, kind, data, source, tries + (h not in early), now,
                                   due=entry_due[h] if h in early else None)
                if verdict is True:
                    outbox.stored(kind)
            outbox.out()
            self._deliver(delivered)

    def _deliver(self, delivered, tries=0):
        """Hand pieces to the application. One it refuses for now (on_piece returns False) is offered again here,
        a few times; an urgent one delivered wakes the pieces that may wait for it."""
        if self.on_piece is None:
            return
        now = self.clock()
        for h, kind, data in delivered:
            if kind in self.background_kinds and self._to_writer(h, kind, data, tries):
                continue
            self._deliver_one(h, kind, data, tries, now)

    def _deliver_one(self, h, kind, data, tries, now):
        if self.on_piece(h.hex(), kind, data) is False:
            with self._lock:
                if tries < len(REDELIVER_DELAYS) and len(self._redeliver) < MAX_REDELIVER:
                    self._redeliver.append((now + REDELIVER_DELAYS[tries], tries + 1, h, kind, data))
                else:
                    self.stats["undelivered"] += 1
            return
        if tries:
            self.stats["redelivered"] += 1
        if kind in self.background_kinds and self.wake_keys is not None:
            gives = self._keys(kind, data)[1]  # delivered now: its waiting pieces are judged again (see _accept)
            with self._lock:
                self._bring(gives)
        if kind in URGENT_KINDS:
            self._wake_pending()  # a take waiting for this report is judged again at the next turn

    def _to_writer(self, h, kind, data, tries):
        """Hand a delivery to the writer thread (started at its first one). False when its queue is full."""
        with self._lock:
            if self._writer is None:
                self._writer = threading.Thread(target=self._write, name="work-relay-writer", daemon=True)
                self._writer.start()
        try:
            self._writes.put_nowait((h, kind, data, tries))
        except queue.Full:
            self.stats["writer_full"] += 1
            return False
        self.stats["background"] += 1
        return True

    def _write(self):
        while True:
            h, kind, data, tries = self._writes.get()
            try:
                self._deliver_one(h, kind, data, tries, self.clock())
            except Exception:
                with self._lock:
                    self.stats["errors"] += 1
                    if tries < len(REDELIVER_DELAYS) and len(self._redeliver) < MAX_REDELIVER:
                        self._redeliver.append((self.clock() + REDELIVER_DELAYS[tries], tries + 1, h, kind, data))
            finally:
                self._writes.task_done()

    def _retry_deliveries(self, now, control=False):
        with self._lock:
            due = [entry for entry in self._redeliver if entry[0] <= now and (entry[3] in CONTROL_KINDS) == control]
            if not due:
                return
            self._redeliver = deque(entry for entry in self._redeliver
                                    if entry[0] > now or (entry[3] in CONTROL_KINDS) != control)
        for _, tries, h, kind, data in due:
            self._deliver([(h, kind, data)], tries)

    # ---------------------------------------------------------------- local pieces
    def withdraw_publications(self, hashes):
        """A local publisher retired these exact ids before its next announcement.
        No rejection mark: the branch may return. Keep other pieces and rate limits.
        """
        with self._lock:
            for h in hashes:
                pending = self._pending.get(h)
                if pending is not None and pending[2] is None:
                    self._drop_pending(h)
                stored = self._store.pop(h, None)
                if stored is not None:
                    self._store_bytes -= len(stored[1])
                    self._seen.discard(h)
                    for state in self._peers.values():
                        state.invq.pop(h, None)
                        state.known.discard(h)

    def wake_for(self, keys):
        """Something these pending pieces wait for arrived outside the relay (a new head): they are judged again at
        the next turn, at most WAKE_MAX (keyed wake only)."""
        if self.wake_keys is None:
            return
        with self._lock:
            self._bring(set(keys), woken=True)

    def reannounce(self, kinds):
        """Announce again the stored pieces of these kinds to every neighbour, even those already told.

        Each hash is announced once per neighbour; a neighbour that could not judge a piece then (another
        branch, a reorganisation still to come) dropped it after its hold and would never see it again. Only
        stored pieces are announced: a neighbour that has one skips it, one that dropped it asks for it."""
        kinds = frozenset(kinds)
        with self._lock:
            held = [h for h, (kind, _) in self._store.items() if kind in kinds]
            for state in self._peers.values():
                for h in held:
                    state.known.discard(h)
                    self._announce(state, h)
        return len(held)

    def publish(self, kind, data, *, flush=True):
        """Store a local piece and announce it to every neighbour.

        Returns its hex id once stored, else None: invalid, or verify cannot judge it
        yet (it is then kept aside and announced as soon as verify accepts it)."""
        _check_piece(kind, data)
        data = bytes(data)
        h = piece_id(kind, data)
        with self._lock:
            if h in self._store:
                return h.hex()
            if self._seen.get(h) == _REJECTED or h in self._pending:
                return None
        verdict = self._judge(kind, data)
        with self._lock:
            if h in self._store:
                return h.hex()
            if verdict is False or verdict == STALE:
                self._refuse(h, verdict, None, self.clock())
                return None
            if verdict is None:
                if h not in self._pending:
                    self._hold(h, kind, data, None, 0, self.clock())
                return None
            self._accept(h, kind, data, source=None)
            self.stats["published"] += 1
        if flush:
            self.flush()
        return h.hex()

    def _keys(self, kind, data):
        """(waits, gives) of a piece, as frozensets; an error or no answer means none."""
        try:
            waits, gives = self.wake_keys(kind, data)
            return frozenset(waits), frozenset(gives)
        except Exception:
            return frozenset(), frozenset()

    def _accept(self, h, kind, data, source):
        # A neighbour's piece the writer thread delivers wakes its waiting pieces once it is delivered, never here:
        # woken now, a take waiting for this report was judged before the report was written, stayed "not yet", and
        # its wake was spent (bench zero-doublon37, 20 Dec 2026: a report's audits never reached a block). As Bitcoin
        # Core's orphanage, the children are re-examined when the parent is connected, not when it is received.
        deferred = source is not None and kind in self.background_kinds
        if self.wake_keys is not None and not deferred:
            gives = self._keys(kind, data)[1]
            if gives:
                self._bring(gives, woken=True)  # a local admission wakes too (Astra), not only a neighbour's delivery
        self._urgent.items.pop(h, None)
        if source is None and kind in URGENT_KINDS:
            self._own.add(h)
        self._store[h] = (kind, data)
        self._store_bytes += len(data)
        self._seen.add(h, _HAVE)
        while len(self._store) > self.max_pieces or self._store_bytes > self.max_bytes:
            _, (_, old) = self._store.popitem(last=False)
            self._store_bytes -= len(old)
        for peer, state in self._peers.items():
            if peer != source:
                self._announce(state, h, fresh_answer=source is None and kind in ANSWER_KINDS)

    def _announce(self, state, h, *, fresh_answer=False):
        if h in state.known or h in state.invq:
            return
        state.invq[h] = fresh_answer
        piece = self._store.get(h)
        if piece is not None and piece[0] in URGENT_KINDS:
            state.invq.move_to_end(h, last=False)
            _remember(state.urgent_inv, h)
        elif fresh_answer:
            state.invq.move_to_end(h, last=False)
        if len(state.invq) > self.max_queue:
            _evict(state.invq, state.urgent_inv, last=fresh_answer)
            self.stats["dropped"] += 1

    def _want(self, state, h, size, not_before=0.0, front=False):
        urgent = h in self._urgent.items  # a reservation asked again elsewhere keeps its place
        state.wanted[h] = (size, not_before)
        if urgent:
            _remember(state.urgent_get, h)
        if front or urgent:
            state.wanted.move_to_end(h, last=False)
            if not urgent:
                _urgent_ahead(state.wanted, state.urgent_get)  # an ordinary hash asked again goes behind them
        while len(state.wanted) > self.max_queue:
            _evict(state.wanted, state.urgent_get, last=front and not urgent)
            self.stats["dropped"] += 1

    def _requeue(self, h, size, exclude):
        """A requested hash did not come back: ask the other neighbours that know it."""
        if h in self._store or h in self._seen or h in self._pending:
            return
        for peer, state in self._peers.items():
            if peer != exclude and h in state.known and h not in state.wanted:
                self._want(state, h, size)

    # ---------------------------------------------------------------- neighbours
    def _peer(self, peer):
        state = self._peers.get(peer)
        if state is None:
            state = self._peers[peer] = _Peer(self.max_known)
            for h in self._store:  # a new neighbour learns what we hold
                self._announce(state, h)
        return state

    def refresh_peers(self):
        try:
            current = set(self.transport.peers())
        except Exception:
            self.stats["errors"] += 1
            return
        with self._lock:
            for peer in list(self._peers):
                if peer not in current:
                    self._lose(peer)
            for peer in current:
                self._peer(peer)

    def _lose(self, peer):
        state = self._peers.pop(peer)
        for kind, items, _ in state.outstanding.values():
            if kind == "get":
                for h, size in items:
                    if self._in_flight.get(h) == peer:
                        del self._in_flight[h]
                    self._requeue(h, size, exclude=peer)
        self.stats["peer_lost"] += 1

    def maintain(self, now=None):
        """The costly half of a turn: reports, audits, Golds and near misses, judged and delivered."""
        now = self.clock() if now is None else now
        if now >= self._next_refresh:
            self._next_refresh = now + PEER_REFRESH
            self.refresh_peers()
        self._take_bodies(now)
        self._retry_deliveries(now)
        self._recheck_pending(now)

    def control_turn(self, now=None):
        """The network half of a turn, on its own thread (bench zero-doublon42, WIZZ, 20 Dec 2026, 17:03: range 70
        waited 6 s at its door, then 4 s at node A, while the relay's single thread was inside one costly piece):
        expired exchanges, then lease ends, reservations and audit takes. Nothing costly ever runs here."""
        now = self.clock() if now is None else now
        self._expire(now)
        self._take_bodies(now, control=True)
        self._retry_deliveries(now, control=True)
        self._recheck_pending(now, control=True)
        self.flush(now)

    def _expire(self, now):
        with self._lock:
            for peer, state in list(self._peers.items()):
                for xid in [x for x, entry in state.outstanding.items() if entry[2] <= now]:
                    kind, items, _ = state.outstanding.pop(xid)
                    self.stats["expired"] += 1
                    self._unanswered(state, now)
                    self._undo(peer, state, kind, items)
                    if kind == "get":
                        # One miss for the whole request: a frozen honest neighbour must not become
                        # unreliable at once (the silent backoff already slows one that lets requests expire).
                        state.misses.append(now)
                        self.stats["missed"] += 1
                        for h, size in items:
                            self._requeue(h, size, exclude=peer)
                for kind, items, deadline in state.outstanding.values():
                    if kind == "get" and deadline - EXCHANGE_LIFETIME + URGENT_STALL <= now:
                        self._unstall(peer, items)

    def _take_bodies(self, now, control=False):
        """Judge the pieces neighbours sent, outside the lock: this thread's half of them."""
        with self._lock:
            bodies = [b for b in self._bodies if (b[2] in CONTROL_KINDS) == control]
            if bodies:
                self._bodies = deque(b for b in self._bodies if (b[2] in CONTROL_KINDS) != control)
        try:
            self._judge_bodies(bodies, now)
        finally:
            with self._lock:  # in flight until judged: no other neighbour is asked for it meanwhile
                for peer, h, *_ in bodies:
                    if self._in_flight.get(h) == peer:
                        del self._in_flight[h]

    def _judge_bodies(self, bodies, now):
        outbox = _Outbox(self)
        for tier in _tiers(bodies, lambda b: b[2]):
            delivered = []
            for peer, h, kind, data in tier:
                outbox.due(kind)
                with self._lock:  # a body a data reply already brought costs no second verify (Astra)
                    if h in self._store or h in self._seen or h in self._pending:
                        self.stats["duplicate"] += 1
                        continue
                verdict = self._judge(kind, data)
                with self._lock:
                    if h in self._store or h in self._seen or h in self._pending:
                        self.stats["duplicate"] += 1
                        continue
                    self._drop_wanted(h)
                    if verdict is True:
                        self._accept(h, kind, data, source=peer)
                        self.stats["received"] += 1
                        delivered.append((h, kind, data))
                    elif verdict is False or verdict == STALE:
                        self._refuse(h, verdict, peer, now)
                    else:
                        self._hold(h, kind, data, peer, 0, now)
                if verdict is True:
                    outbox.stored(kind)
            outbox.out()
            self._deliver(delivered)  # a rank delivered before the next is judged: the take after its report sees it

    def _drop_wanted(self, h):
        for state in self._peers.values():
            state.wanted.pop(h, None)

    def _unstall(self, peer, items):
        """URGENT_STALL: the urgent hashes of a get this neighbour has not answered are asked of another neighbour
        that announced them. The get stays open: whichever answer comes first is kept, the other is a duplicate."""
        for h, size in items:
            if (self._in_flight.get(h) == peer and h in self._urgent.items and h not in self._store
                    and h not in self._seen and h not in self._pending
                    and any(p != peer and h in s.known for p, s in self._peers.items())):
                del self._in_flight[h]
                self.stats["stalled"] += 1
                self._requeue(h, size, exclude=peer)

    def _unanswered(self, state, now):
        """An own offer expired unanswered; from the second in a row, back the neighbour off."""
        state.silent += 1
        if state.silent >= SILENT_AFTER:
            delay = min(SILENT_BACKOFF * 2 ** min(state.silent - SILENT_AFTER, 16), SILENT_BACKOFF_MAX)
            state.quiet_until = now + delay
            self.stats["silent_backoff"] += 1

    def forget_heard(self):
        """What the neighbours said before is old: heard() waits for each of them to speak again."""
        with self._lock:
            for state in self._peers.values():
                state.spoke = False

    def judge_again(self):
        """This node can judge now: what it held since before is judged at the next turn. A reservation received in the
        first second waited 1, 2, 4, 8, then 16 s: past the first draw, which took the same ticket, and the miner
        computed it a second time (bench lot158, 31 Dec 2026)."""
        now = self.clock()
        with self._lock:
            for h, (kind, data, source, _, _) in self._pending.items():
                if kind in CONTROL_KINDS:
                    self._pending[h] = (kind, data, source, 0, now)

    def heard(self):
        """Has every neighbour said what it holds, and is every urgent piece they named (reservations first) here?"""
        with self._lock:
            if not self._peers or not all(state.spoke for state in self._peers.values()):
                return False
            if (any(kind in CONTROL_KINDS for _, _, kind, _ in self._bodies)
                    or any(entry[0] == "reservation" for entry in self._pending.values())):  # signed on a block to come
                return False
            here = {h for _, h, _, _ in self._bodies}  # a report that waits for its judgement tells nothing about tickets
            named = {h for state in self._peers.values() for h in _live(state.urgent_get, state.wanted)}
            named.update(h for h in self._in_flight if h in self._urgent.items)
            return all(h in here or h in self._store or h in self._seen or h in self._pending for h in named)

    def _undo(self, peer, state, kind, items):
        """An own offer was refused or expired unanswered: its work goes back to the queues."""
        if kind == "inv":
            for h, _ in reversed(items):
                state.known.discard(h)
                state.invq[h] = None
                state.invq.move_to_end(h, last=False)
                if h in self._store and self._store[h][0] in URGENT_KINDS:
                    _remember(state.urgent_inv, h)
            # An ordinary offer put back never goes before an urgent piece (Astra, point 2, 20 Dec 2026).
            _urgent_ahead(state.invq, state.urgent_inv)
            while len(state.invq) > self.max_queue:
                _evict(state.invq, state.urgent_inv, last=True)
                self.stats["dropped"] += 1
        else:
            for h, size in reversed(items):
                if self._in_flight.get(h) == peer:
                    del self._in_flight[h]
                if h not in self._store and h not in self._seen and h not in self._pending:
                    self._want(state, h, size, front=True)

    # ---------------------------------------------------------------- sending
    def flush(self, now=None):
        """Send what can be sent now; a full neighbour is skipped, never waited for. Each frame is prepared under the
        lock and sent outside it: one thread's slow send never holds the other thread."""
        now = self.clock() if now is None else now
        with self._lock:
            peers = list(self._peers.items())
            if not peers:
                return
            self._rr = (self._rr + 1) % len(peers)
            peers = peers[self._rr:] + peers[:self._rr]
        for peer, state in peers:
            while True:
                with self._lock:
                    built = self._next_frame(peer, state, now)
                    if built is None:
                        break
                    kind, items, payload = built
                    xid = token_hex(16)
                    state.outstanding[xid] = (kind, items, now + EXCHANGE_LIFETIME)
                try:
                    sent = self.transport.send(peer, xid, False, payload) is True
                except Exception:
                    sent = False
                    self.stats["send_error"] += 1
                with self._lock:
                    if sent:
                        self.stats[kind + "_frames"] += 1
                        self.stats[kind + "_hashes"] += len(items)
                        continue
                    self.stats["full"] += 1
                    if state.outstanding.pop(xid, None) is not None:
                        self._undo(peer, state, kind, items)
                    state.blocked_until = now + FULL_BACKOFF
                    break

    def _next_frame(self, peer, state, now):
        """The next (kind, items, payload) this neighbour may be sent now, or None."""
        if self._peers.get(peer) is not state or state.blocked_until > now:
            return None
        in_flight = sum(len(other.outstanding) for other in self._peers.values())
        reserve_total = min(CONTROL_TOTAL, MAX_IN_FLIGHT - self.max_in_flight)
        silent = state.silent >= SILENT_AFTER
        if silent and state.quiet_until > now and not self._urgent_first(state):
            return None  # backed off, except for an urgent piece: one frame at a time still goes
        limit = 1 if silent else self.max_per_peer
        reserve = min(CONTROL_SLOTS, MAX_PER_PEER - limit)
        control = len(state.outstanding) >= limit or in_flight >= self.max_in_flight
        if control and not (len(state.outstanding) < limit + reserve and in_flight < self.max_in_flight + reserve_total
                            and self._control_first(state)):
            return None
        # A long run of ordinary GETs must leave an exchange for a new local announcement.
        if (not control and state.invq and (state.urgent_inv or next(iter(state.invq.values())))
                and not any(k == "inv" for k, _, _ in state.outstanding.values())):
            announcement = self._build_inv(state)
            if announcement:
                return announcement
        return (not self.only_notes
                and self._build_get(peer, state, now, urgent_only=control or len(self._bodies) >= MAX_BODIES)
                or self._build_inv(state, urgent_only=control))

    @staticmethod
    def _unreliable(state, now):
        while state.misses and state.misses[0] <= now - STRIKE_WINDOW:
            state.misses.popleft()
        return len(state.misses) >= MISS_LIMIT

    def _control_first(self, state):
        """May the reserved exchange go now? Only for a lease end or a reservation, or an urgent hash whose kind is not
        known yet (Astra, NO-GO of 20 Dec 2026: three reports took a neighbour's three exchanges, a reservation waited)."""
        return bool(_live(state.urgent_get, state.wanted) or self._control_inv(state))

    def _control_inv(self, state):
        return [h for h in _live(state.urgent_inv, state.invq) if h in self._store and self._store[h][0] in CONTROL_KINDS]

    def _urgent_first(self, state):
        """Is an urgent piece waiting in this neighbour's queues, wherever it sits (Astra, 20 Dec 2026)?"""
        return bool(_live(state.urgent_get, state.wanted) or _live(state.urgent_inv, state.invq))

    def _build_get(self, peer, state, now, urgent_only=False):
        # A neighbour that keeps announcing hashes it never delivers (hostile-peer audit, I3) is asked
        # last: a hash that a reliable neighbour still wants to give us, and can be asked now, goes to
        # that one. It is no strike, an honest neighbour may have dropped a piece since it announced
        # it, and the hash stays wanted here: the moment no reliable neighbour can serve it (it
        # answered without the piece, is backed off or muted), this one is asked. Nothing waits.
        others = ([s for p, s in self._peers.items()
                   if p != peer and not self._unreliable(s, now) and s.quiet_until <= now and not self._muted(s, now)]
                  if self._unreliable(state, now) else None)
        items, budget, scanned = [], MAX_FRAME - _FRAME_SLACK, 0
        # The control lane carries urgent hashes only, wherever they sit in the queue.
        source = ([(h, state.wanted[h]) for h in _live(state.urgent_get, state.wanted)] if urgent_only
                  else list(state.wanted.items()))
        for h, (size, not_before) in source:
            if others and any(h in other.wanted for other in others):
                # Deferred, not counted as scanned, and moved back so the hashes only this
                # neighbour knows are reached.
                state.wanted.move_to_end(h)
                self.stats["asked_last"] += 1
                continue
            scanned += 1
            if scanned > 4 * GET_MAX:
                break
            if h in self._store or h in self._seen:
                del state.wanted[h]
                continue
            if h in self._in_flight or h in self._pending or not_before > now:
                continue  # asked elsewhere, waiting for a verdict, or not yet: kept as a fallback
            cost = 32 + 8 + _b64_len(size)
            if items and cost > budget:
                break
            del state.wanted[h]
            state.urgent_get.pop(h, None)
            items.append((h, size))
            budget -= cost
            if len(items) >= GET_MAX:
                break
        if not items:
            return None
        for h, _ in items:
            self._in_flight[h] = peer
        return "get", items, _frame("get", h="".join(h.hex() for h, _ in items))

    def _build_inv(self, state, urgent_only=False):
        items, answers = [], []
        # Control comes first even in an ordinary frame, including at a nearly full receiver.
        if urgent_only:
            controls = deque(self._control_inv(state))
        else:
            # Preserve redraw/retry order within each class. Reports precede their answers.
            priority = (h for h in state.invq if h in state.urgent_inv and h in self._store)
            controls = deque(sorted(priority, key=lambda h: self._store[h][0] not in CONTROL_KINDS)) if state.urgent_inv else deque()
        while state.invq and len(items) < INV_MAX:
            if controls:
                h = controls.popleft()
                del state.invq[h]
                fresh_answer = False
            elif urgent_only:
                break
            else:
                h, fresh_answer = state.invq.popitem(last=False)
            state.urgent_inv.pop(h, None)
            piece = self._store.get(h)
            if piece is None or h in state.known:
                continue  # evicted, or the neighbour has it already
            if fresh_answer:
                answers.append(len(items))
            items.append((h, len(piece[1])))
        if not items:
            return None
        for h, _ in items:
            state.known.add(h)
        urgent = [i for i, (h, _) in enumerate(items) if self._store[h][0] in URGENT_KINDS]
        # Reserve room for control pieces first. A bare answer hash must not trigger a control GET.
        candidates = urgent + answers
        fields = dict(u=candidates) if candidates else {}
        base = len(_frame("inv", h="".join(h.hex() for h, _ in items), s=[s for _, s in items], **fields))
        budget, bodies = MAX_FRAME - base - _FRAME_SLACK, []
        for i in candidates:
            h = items[i][0]
            kind, data = self._store[h]
            if kind not in ANSWER_KINDS and h not in self._own:
                continue
            cost = len(kind) + _b64_len(len(data)) + 16
            if cost > budget:
                break
            if kind in ANSWER_KINDS:
                urgent.append(i)
            bodies.append([i, kind, base64.b64encode(data).decode("ascii")])
            budget -= cost
        fields = dict(u=urgent) if urgent else {}
        if bodies:
            fields["p"] = bodies
            self.stats["bodies_out"] += len(bodies)
        return "inv", items, _frame("inv", h="".join(h.hex() for h, _ in items), s=[s for _, s in items], **fields)

    # ---------------------------------------------------------------- receiving
    def handle_offer(self, peer, xid, payload):
        """Answer a neighbour's offer at once. Returns the reply payload to send with reply=True."""
        now = self.clock()
        with self._lock:
            state = self._peer(peer)
            try:
                frame = json.loads(payload)
                if type(frame) is not dict or frame.get("v") != SCHEMA:
                    raise ValueError("not a relay frame")
                kind = frame.get("t")
                if kind == "inv":
                    return self._on_inv(peer, state, frame, now)
                if kind == "get":
                    return self._on_get(state, frame, now)
                raise ValueError("unknown relay frame")
            except (ValueError, TypeError, KeyError, RecursionError):
                self.stats["bad_frame"] += 1
                return _frame("ack", e="bad")

    def _on_inv(self, peer, state, frame, now):
        hashes = _hashes(frame["h"], INV_MAX)
        sizes = frame["s"]
        if (type(sizes) is not list or len(sizes) != len(hashes)
                or any(type(s) is not int or not 0 < s <= MAX_PIECE for s in sizes)):
            raise ValueError("bad sizes")
        urgent = frame.get("u", [])
        if type(urgent) is not list or any(type(i) is not int or not 0 <= i < len(hashes) for i in urgent):
            raise ValueError("bad urgent list")
        urgent = set(urgent)
        carried = {} if self.only_notes else self._carried(frame, hashes, sizes, urgent)
        # A known answer that overflowed the receive queue must use an ordinary GET.
        urgent.difference_update(i for i, (kind, _) in carried.items() if kind in ANSWER_KINDS)
        for i in urgent:
            self._urgent.add(hashes[i], True)
        state.spoke = True
        if not self._muted(state, now):
            for i, (h, size) in enumerate(zip(hashes, sizes)):
                state.known.add(h)
                state.invq.pop(h, None)
                if h in self._store or h in self._seen:
                    continue
                if i in carried and h not in self._pending and len(self._bodies) < MAX_BODIES:
                    kind, data = carried[i]
                    self._bodies.append((peer, h, kind, data))
                    self.stats["bodies_in"] += 1
                    continue
                if h in state.wanted:
                    if i in urgent:
                        state.wanted.move_to_end(h, last=False)
                    continue
                self._want(state, h, size, front=i in urgent)
        return _frame("ack")

    @staticmethod
    def _carried(frame, hashes, sizes, urgent):
        """{index: (kind, bytes)} of the urgent pieces an inv carries, each matching its announced hash and size.
        One that does not match is left out: it is asked with a get as before."""
        parts, found = frame.get("p", []), {}
        if type(parts) is not list:
            raise ValueError("bad carried pieces")
        for part in parts[:len(urgent)]:
            try:
                i, kind, text = part
                if type(i) is not int or i not in urgent or i in found or not isinstance(text, str):
                    continue
                data = base64.b64decode(text.encode("ascii"), validate=True)
                _check_piece(kind, data)
            except (ValueError, TypeError, binascii.Error, UnicodeError):
                continue
            if len(data) == sizes[i] and piece_id(kind, data) == hashes[i]:
                found[i] = (kind, data)
        return found

    def _on_get(self, state, frame, now):
        parts, rest, later, budget = [], [], [], MAX_FRAME - _FRAME_SLACK
        for h in _hashes(frame["h"], GET_MAX):
            piece = self._store.get(h)
            if piece is None:
                continue
            last = state.sent.get(h)
            if last is not None:
                if last[1] >= RESEND_LIMIT:
                    self.stats["resend_refused"] += 1
                    continue
                if now - last[0] < EXCHANGE_LIFETIME:
                    later.append(h)  # our reply may still be on its way: ask again later
                    continue
            kind, data = piece
            cost = len(kind) + _b64_len(len(data)) + 8
            if cost > budget:
                rest.append(h)  # did not fit: the neighbour asks again
                continue
            parts.append([kind, base64.b64encode(data).decode("ascii")])
            budget -= cost
            state.sent.add(h, (now, 1 if last is None else last[1] + 1))
            state.known.add(h)
            if last is not None:
                self.stats["resent"] += 1
        self.stats["data_frames"] += 1
        self.stats["data_pieces"] += len(parts)
        return _frame("data", p=parts, r="".join(h.hex() for h in rest), w="".join(h.hex() for h in later))

    def handle_reply(self, peer, xid, payload):
        """Take the reply to an own offer: its exchange is free again, its pieces join the bodies to judge. Returns
        False if it does not belong to this relay."""
        now = self.clock()
        with self._lock:
            state = self._peers.get(peer)
            entry = state.outstanding.pop(xid, None) if state is not None else None
            if entry is None:
                self.stats["stray_reply"] += 1
                return False
            kind, items, _ = entry
            state.silent, state.quiet_until = 0, 0.0  # it answers: no longer backed off
            if kind == "inv":
                return True
            sizes = dict(items)
            kept, again, later, malformed = set(), set(), set(), False
            try:
                frame = json.loads(payload)
                if type(frame) is not dict or frame.get("v") != SCHEMA or frame.get("t") != "data":
                    raise ValueError("not a data reply")
                parts = frame["p"]
                if type(parts) is not list:
                    raise ValueError("bad parts")
                for part in parts:
                    if type(part) is not list or len(part) != 2:
                        raise ValueError("bad part")
                    piece_kind, text = part
                    if not isinstance(text, str):
                        raise ValueError("bad part")
                    data = base64.b64decode(text.encode("ascii"), validate=True)
                    _check_piece(piece_kind, data)
                    h = piece_id(piece_kind, data)
                    if h not in sizes:
                        self.stats["unrequested"] += 1
                        continue
                    state.known.add(h)
                    if h in self._store or h in self._seen or h in self._pending:
                        self.stats["duplicate"] += 1
                        continue
                    if h not in kept:
                        kept.add(h)
                        self._bodies.append((peer, h, piece_kind, data))
                for field, target in (("r", again), ("w", later)):
                    text = frame.get(field, "")
                    target.update(h for h in (_hashes(text, GET_MAX) if text else []) if h in sizes)
            except (ValueError, TypeError, KeyError, RecursionError, binascii.Error, UnicodeError):
                self.stats["bad_frame"] += 1
                malformed = True
            for h, size in sizes.items():
                if h in kept:
                    continue  # in flight until judged (_take_bodies)
                if self._in_flight.get(h) == peer:
                    del self._in_flight[h]
                if h in self._store or h in self._seen or h in self._pending:
                    continue
                if h in again:
                    self._want(state, h, size, front=True)
                    continue
                if h in later:
                    self._want(state, h, size, not_before=now + EXCHANGE_LIFETIME)
                else:
                    # Two empty replies must not send us back and forth forever. A new inv restores this source.
                    state.known.discard(h)
                    if not malformed:
                        state.misses.append(now)
                        self.stats["missed"] += 1
                self._requeue(h, size, exclude=peer)
            if malformed:
                state.misses.append(now)  # a malformed answer counts once, like an expired request
                self.stats["missed"] += 1
        return True

    # ---------------------------------------------------------------- drivers
    def step(self, max_messages=64):
        """One non-blocking turn of both halves: own replies, then offers, then judging and sending."""
        handled = 0
        for reply in (True, False):
            while handled < max_messages:
                message = self.transport.poll(reply, 0)
                if message is None:
                    break
                handled += 1
                self._dispatch(reply, message)
        self.control_turn()
        self.maintain()
        self.flush()
        return handled

    def _dispatch(self, reply, message):
        peer, xid, payload = message["peer"], message["id"], message["payload"]
        if reply:
            self.handle_reply(peer, xid, payload)
        else:
            answer = self.handle_offer(peer, xid, payload)
            try:
                self.transport.send(peer, xid, True, answer)
            except Exception:
                self.stats["send_error"] += 1
