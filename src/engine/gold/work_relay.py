"""Neighbour-to-neighbour relay of signed pieces over Core's native Work transport.

Plan 81 (sections 14 and 15): no HTTPS gateway and no public relay. Every full
node relays signed pieces (tickets, reports, audits, receipts) to its direct
Core neighbours only, through the `-pgnworkp2p` request/response transport,
with an inv/getdata exchange:

  inv  (offer)  many piece hashes and sizes in one frame; answered at once
                with an ack, so the slot is freed without waiting.
  get  (offer)  the hashes this node lacks; answered at once with the pieces
                that fit in one 64 KB reply ("data"), plus the hashes that did
                not fit (asked again in the next request).

A piece is identified by sha256(kind || 0x00 || bytes): the kind is bound to
the identity, so a neighbour cannot make a valid piece fail as another kind
and poison its hash. A received piece is checked by the caller-supplied
verify(kind, bytes) before it is stored or announced; a rejected hash is never
requested again. Every hash is announced at most once and sent at most once to
each neighbour, and is requested from at most one neighbour at a time.

Transport rules honoured (pgn/work_transport.h): at most 4 exchanges in flight
per neighbour and per direction, 32 per direction, 15 s lifetime; a received
offer keeps its slot until it is answered, an own offer until its reply is
polled. Hence: every offer is answered immediately, own replies are polled
immediately, at most 4 own offers per neighbour are outstanding, and a full
neighbour never blocks the others (its work stays queued, the others go on).

Memory is bounded: an LRU of seen hashes, a cap on stored pieces and bytes,
and per-neighbour caps on the announce queue, the wanted list and the
remembered hashes.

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
from collections import OrderedDict
import hashlib
import json
import re
from secrets import token_hex
import threading
import time


SCHEMA = "pgnrelay1"
MAX_FRAME = 64 * 1024          # Core MAX_PAYLOAD
MAX_PIECE = 48000              # base64 of one piece plus framing fits one 64 KB reply
MAX_PER_PEER = 4               # Core MAX_PER_PEER, own offers in flight per neighbour
EXCHANGE_LIFETIME = 15.0       # Core EXCHANGE_LIFETIME, seconds
MAX_WAIT_MS = 250              # Core MAX_WAIT
INV_MAX = 800                  # hashes per inv frame (about 57 KB)
GET_MAX = 512                  # hashes per get frame
FULL_BACKOFF = 0.05            # seconds before trying a refusing neighbour again
PEER_REFRESH = 1.0             # seconds between peer list reads
INVALID_LIMIT = 8              # invalid pieces after which a neighbour's announces are ignored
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


class _Peer:
    __slots__ = ("known", "sent", "invq", "wanted", "outstanding", "blocked_until", "invalid")

    def __init__(self, cap):
        self.known = _Lru(cap)       # hashes this neighbour has or was told about
        self.sent = _Lru(cap)        # hashes whose bytes went to this neighbour
        self.invq = OrderedDict()    # hashes to announce to it, oldest first
        self.wanted = OrderedDict()  # hash -> size it announced and we lack
        self.outstanding = {}        # own exchange id -> (type, [(hash, size)], deadline)
        self.blocked_until = 0.0
        self.invalid = 0


class WorkRelay:
    def __init__(self, transport, verify, *, on_piece=None, clock=time.monotonic,
                 max_pieces=4096, max_bytes=32 << 20, max_seen=65536,
                 max_known=16384, max_queue=8192):
        if max_seen < max_pieces:
            raise ValueError("max_seen must cover max_pieces")
        self.transport = transport
        self.verify = verify
        self.on_piece = on_piece
        self.clock = clock
        self.max_pieces, self.max_bytes = max_pieces, max_bytes
        self.max_known, self.max_queue = max_known, max_queue
        self._store = OrderedDict()       # hash -> (kind, bytes), oldest first
        self._store_bytes = 0
        self._seen = _Lru(max_seen)       # hash -> _HAVE | _REJECTED
        self._in_flight = {}              # hash -> peer asked for it
        self._peers = {}                  # peer id -> _Peer
        self._next_refresh = 0.0
        self._rr = 0
        self._lock = threading.RLock()
        self._stop = threading.Event()
        self._threads = []
        self.stats = dict.fromkeys((
            "published", "received", "invalid", "duplicate", "unrequested", "bad_frame",
            "inv_frames", "inv_hashes", "get_frames", "get_hashes", "data_frames", "data_pieces",
            "resend_refused", "full", "send_error", "expired", "dropped", "stray_reply",
            "peer_lost", "errors"), 0)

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
                in_flight=len(self._in_flight), peers=len(self._peers),
                known=max((len(p.known) for p in self._peers.values()), default=0),
                sent=max((len(p.sent) for p in self._peers.values()), default=0),
                invq=max((len(p.invq) for p in self._peers.values()), default=0),
                wanted=max((len(p.wanted) for p in self._peers.values()), default=0),
                outstanding=max((len(p.outstanding) for p in self._peers.values()), default=0))

    # ---------------------------------------------------------------- local pieces
    def publish(self, kind, data, *, flush=True):
        """Store a local piece and announce it to every neighbour. Returns its hex id, or None if invalid."""
        _check_piece(kind, data)
        data = bytes(data)
        h = piece_id(kind, data)
        with self._lock:
            if h in self._store or h in self._seen:
                return h.hex() if self._seen.get(h) != _REJECTED else None
        if not self.verify(kind, data):
            with self._lock:
                self._seen.add(h, _REJECTED)
                self.stats["invalid"] += 1
            return None
        with self._lock:
            self._accept(h, kind, data, source=None)
            self.stats["published"] += 1
            if flush:
                self.flush()
        return h.hex()

    def _accept(self, h, kind, data, source):
        self._store[h] = (kind, data)
        self._store_bytes += len(data)
        self._seen.add(h, _HAVE)
        while len(self._store) > self.max_pieces or self._store_bytes > self.max_bytes:
            _, (_, old) = self._store.popitem(last=False)
            self._store_bytes -= len(old)
        for peer, state in self._peers.items():
            if peer != source:
                self._announce(state, h)

    def _announce(self, state, h):
        if h in state.known or h in state.invq:
            return
        state.invq[h] = None
        if len(state.invq) > self.max_queue:
            state.invq.popitem(last=False)
            self.stats["dropped"] += 1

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
                for h, _ in items:
                    if self._in_flight.get(h) == peer:
                        del self._in_flight[h]
        self.stats["peer_lost"] += 1

    def maintain(self, now=None):
        now = self.clock() if now is None else now
        if now >= self._next_refresh:
            self._next_refresh = now + PEER_REFRESH
            self.refresh_peers()
        with self._lock:
            for peer, state in self._peers.items():
                for xid in [x for x, entry in state.outstanding.items() if entry[2] <= now]:
                    kind, items, _ = state.outstanding.pop(xid)
                    self.stats["expired"] += 1
                    self._undo(peer, state, kind, items)

    def _undo(self, peer, state, kind, items):
        """An own offer was refused or expired unanswered: its work goes back to the queues."""
        if kind == "inv":
            for h, _ in reversed(items):
                state.known.discard(h)
                state.invq[h] = None
                state.invq.move_to_end(h, last=False)
        else:
            for h, size in reversed(items):
                if self._in_flight.get(h) == peer:
                    del self._in_flight[h]
                if h not in self._store and h not in self._seen:
                    state.wanted[h] = size
                    state.wanted.move_to_end(h, last=False)
        for queue in (state.invq, state.wanted):
            while len(queue) > self.max_queue:
                queue.popitem(last=True)
                self.stats["dropped"] += 1

    # ---------------------------------------------------------------- sending
    def flush(self, now=None):
        """Send what can be sent now; a full neighbour is skipped, never waited for."""
        now = self.clock() if now is None else now
        with self._lock:
            peers = list(self._peers.items())
            if not peers:
                return
            self._rr = (self._rr + 1) % len(peers)
            for peer, state in peers[self._rr:] + peers[:self._rr]:
                while len(state.outstanding) < MAX_PER_PEER and state.blocked_until <= now:
                    built = self._build_get(peer, state) or self._build_inv(state)
                    if built is None:
                        break
                    kind, items, payload = built
                    xid = token_hex(16)
                    try:
                        sent = self.transport.send(peer, xid, False, payload) is True
                    except Exception:
                        sent = False
                        self.stats["send_error"] += 1
                    if not sent:
                        self.stats["full"] += 1
                        self._undo(peer, state, kind, items)
                        state.blocked_until = now + FULL_BACKOFF
                        break
                    state.outstanding[xid] = (kind, items, now + EXCHANGE_LIFETIME)
                    self.stats[kind + "_frames"] += 1
                    self.stats[kind + "_hashes"] += len(items)

    def _build_get(self, peer, state):
        items, budget, scanned = [], MAX_FRAME - _FRAME_SLACK, 0
        for h, size in list(state.wanted.items()):
            scanned += 1
            if scanned > 4 * GET_MAX:
                break
            if h in self._store or h in self._seen:
                del state.wanted[h]
                continue
            if h in self._in_flight:
                continue  # asked from another neighbour; kept here as a fallback
            cost = 32 + 8 + _b64_len(size)
            if items and cost > budget:
                break
            del state.wanted[h]
            items.append((h, size))
            budget -= cost
            if len(items) >= GET_MAX:
                break
        if not items:
            return None
        for h, _ in items:
            self._in_flight[h] = peer
        return "get", items, _frame("get", h="".join(h.hex() for h, _ in items))

    def _build_inv(self, state):
        items = []
        while state.invq and len(items) < INV_MAX:
            h, _ = state.invq.popitem(last=False)
            piece = self._store.get(h)
            if piece is None or h in state.known:
                continue  # evicted, or the neighbour has it already
            items.append((h, len(piece[1])))
        if not items:
            return None
        for h, _ in items:
            state.known.add(h)
        return "inv", items, _frame("inv", h="".join(h.hex() for h, _ in items), s=[s for _, s in items])

    # ---------------------------------------------------------------- receiving
    def handle_offer(self, peer, xid, payload):
        """Answer a neighbour's offer at once. Returns the reply payload to send with reply=True."""
        with self._lock:
            state = self._peer(peer)
            try:
                frame = json.loads(payload)
                if type(frame) is not dict or frame.get("v") != SCHEMA:
                    raise ValueError("not a relay frame")
                kind = frame.get("t")
                if kind == "inv":
                    return self._on_inv(state, frame)
                if kind == "get":
                    return self._on_get(state, frame)
                raise ValueError("unknown relay frame")
            except (ValueError, TypeError, KeyError, RecursionError):
                self.stats["bad_frame"] += 1
                return _frame("ack", e="bad")

    def _on_inv(self, state, frame):
        hashes = _hashes(frame["h"], INV_MAX)
        sizes = frame["s"]
        if (type(sizes) is not list or len(sizes) != len(hashes)
                or any(type(s) is not int or not 0 < s <= MAX_PIECE for s in sizes)):
            raise ValueError("bad sizes")
        if state.invalid < INVALID_LIMIT:
            for h, size in zip(hashes, sizes):
                state.known.add(h)
                state.invq.pop(h, None)
                if h in self._store or h in self._seen or h in state.wanted:
                    continue
                state.wanted[h] = size
                if len(state.wanted) > self.max_queue:
                    state.wanted.popitem(last=False)
                    self.stats["dropped"] += 1
        return _frame("ack")

    def _on_get(self, state, frame):
        parts, rest, budget = [], [], MAX_FRAME - _FRAME_SLACK
        for h in _hashes(frame["h"], GET_MAX):
            piece = self._store.get(h)
            if piece is None:
                continue
            if h in state.sent:
                self.stats["resend_refused"] += 1
                continue
            kind, data = piece
            cost = len(kind) + _b64_len(len(data)) + 8
            if cost > budget:
                rest.append(h)  # did not fit: the neighbour asks again
                continue
            parts.append([kind, base64.b64encode(data).decode("ascii")])
            budget -= cost
            state.sent.add(h)
            state.known.add(h)
        self.stats["data_frames"] += 1
        self.stats["data_pieces"] += len(parts)
        return _frame("data", p=parts, r="".join(h.hex() for h in rest))

    def handle_reply(self, peer, xid, payload):
        """Take the reply to an own offer. Returns False if it does not belong to this relay."""
        with self._lock:
            state = self._peers.get(peer)
            entry = state.outstanding.pop(xid, None) if state is not None else None
            if entry is None:
                self.stats["stray_reply"] += 1
                return False
            kind, items, _ = entry
            if kind == "inv":
                return True
            sizes = dict(items)
            candidates = []
            try:
                frame = json.loads(payload)
                if type(frame) is not dict or frame.get("v") != SCHEMA or frame.get("t") != "data":
                    raise ValueError("not a data reply")
                parts, rest = frame["p"], frame.get("r", "")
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
                    if h in self._store or h in self._seen:
                        self.stats["duplicate"] += 1
                        continue
                    candidates.append((h, piece_kind, data))
                for h in (_hashes(rest, GET_MAX) if rest else []):
                    if h in sizes and h not in self._store and h not in self._seen and self._in_flight.get(h) == peer:
                        del self._in_flight[h]
                        state.wanted[h] = sizes[h]
                        state.wanted.move_to_end(h, last=False)
            except (ValueError, TypeError, KeyError, RecursionError, binascii.Error, UnicodeError):
                self.stats["bad_frame"] += 1
        # Verification may be costly: done outside the lock, the hashes stay in flight meanwhile.
        verdicts = [(h, k, d, bool(self.verify(k, d))) for h, k, d in candidates]
        delivered = []
        with self._lock:
            for h, piece_kind, data, ok in verdicts:
                if h in self._store or h in self._seen:
                    self.stats["duplicate"] += 1
                elif not ok:
                    self._seen.add(h, _REJECTED)
                    self.stats["invalid"] += 1
                    if peer in self._peers:
                        self._peers[peer].invalid += 1
                else:
                    self._accept(h, piece_kind, data, source=peer)
                    self.stats["received"] += 1
                    delivered.append((h, piece_kind, data))
            for h in sizes:
                if self._in_flight.get(h) == peer:
                    del self._in_flight[h]
        if self.on_piece is not None:
            for h, piece_kind, data in delivered:
                self.on_piece(h.hex(), piece_kind, data)
        return True

    # ---------------------------------------------------------------- drivers
    def step(self, max_messages=64):
        """One non-blocking turn: own replies, then offers, then sending."""
        self.maintain()
        handled = 0
        for reply in (True, False):
            while handled < max_messages:
                message = self.transport.poll(reply, 0)
                if message is None:
                    break
                handled += 1
                self._dispatch(reply, message)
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

    def start(self):
        """Two pollers waiting in the Core (offers, own replies), 250 ms at most each."""
        self._stop.clear()
        self.refresh_peers()
        self._threads = [threading.Thread(target=self._pump, args=(reply,), daemon=True,
                                          name="work-relay-" + ("replies" if reply else "offers"))
                         for reply in (True, False)]
        for thread in self._threads:
            thread.start()

    def stop(self, timeout=2.0):
        self._stop.set()
        for thread in self._threads:
            thread.join(timeout)
        self._threads = []

    def _pump(self, reply):
        while not self._stop.is_set():
            try:
                message = self.transport.poll(reply, MAX_WAIT_MS)
                if message is not None:
                    self._dispatch(reply, message)
                if not reply:
                    self.maintain()
                self.flush()
            except Exception:
                with self._lock:
                    self.stats["errors"] += 1
                self._stop.wait(0.2)
